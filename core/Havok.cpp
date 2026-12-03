#include "Havok.h"

#include "HavokPhysics.h"

#include <bit>
#include <cmath>
#include <numbers>

// Both games use the same Havok shapes; mostly the container and some offsets differ.
// Differences, checked against about 10,000 original Fallout 4 collisions:
//  - container: tagfile with its own type descriptions vs. packfile with pointer fixups
//  - hknpShape: an extra "type" byte, so everything after it moves; dispatchType is
//    one lower in Fallout 4
//  - compressed mesh: Fallout 4 keeps "quad is flat" in a bit field, Fallout 76 in
//    the index order (flat if index 1 > index 3). Trees and vertices are identical.
//  - convex hull: Fallout 4 pads the planes to a multiple of four; no connectivity
//  - compound: same tree, the class is called hknpDynamicCompoundShape in Fallout 4
//  - motion: Fallout 4 stores inverse mass and inertia, and needs an entry for
//    keyframed bodies as well
namespace fo76
{
	using namespace havok;

	namespace
	{
		// ---------------------------------------------------------------- translation

		struct Vec4
		{
			float x, y, z, w;
		};

		Vec4 Multiply(const Vec4& a, const Vec4& b)
		{
			return { a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
				a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
				a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
				a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
		}

		Vec4 Rotate(const Vec4& q, const Vec4& v)
		{
			auto r = Multiply(Multiply(q, { v.x, v.y, v.z, 0 }), { -q.x, -q.y, -q.z, q.w });
			return { r.x, r.y, r.z, 0 };
		}

		class PhysicsTranslator final : public Physics
		{
		public:
			PhysicsTranslator(const Tagfile& a_in, Packfile& a_out, Done& a_done, SkeletonMaker a_skeleton) :
				in(a_in), out(a_out), done(a_done), skeleton(std::move(a_skeleton)) {}

			std::size_t Object(const View& o) override
			{
				if (auto it = done.find(o.offset); it != done.end()) {
					return it->second;
				}
				return o.Name().ends_with("Data") && !o.Name().starts_with("hkp") ? System(o) :
				       o.Name().starts_with("hkp")                               ? Constraint(o) :
				                                                                    Shape(o, 0);
			}

		private:
			std::size_t System(const View& s)
			{
				const bool ragdoll = s.Name() == "hknpRagdollData";
				if (!ragdoll && s.Name() != "hknpPhysicsSystemData") {
					Fail("unexpected root " + s.Name());
				}
				const auto root = out.Object(ragdoll ? "hknpRagdollData" : "hknpPhysicsSystemData", ragdoll ? 144 : 128);
				done[s.offset] = root;
				Name(root + 112, s);

				const Array mats(s["materials"]);
				auto        at = out.ArrayAt(root + 16, mats.count, 80);
				for (u32 i = 0; i < mats.count; ++i, at += 80) {
					Material(at, mats[i]);
				}
				const Array props(s["motionProperties"]);
				out.PlainArray(root + 32, props, 64);

				const Array bodies(s["bodyCinfos"]);
				u32         moving = 0;
				for (u32 i = 0; i < bodies.count; ++i) {
					moving += bodies[i].Get<u8>("motionType") != 0;
				}
				auto motion = out.ArrayAt(root + 48, moving, 112);
				at = out.ArrayAt(root + 64, bodies.count, 96);
				u32 next = 0;
				for (u32 i = 0; i < bodies.count; ++i, at += 96) {
					u32 id = 0x7FFFFFFF;
					if (bodies[i].Get<u8>("motionType") != 0) {
						Motion(motion, bodies[i], props.count);
						motion += 112;
						id = next++;
					}
					Body(at, bodies[i], id, mats.count);
				}
				const Array joints(s["constraintCinfos"]);
				at = out.ArrayAt(root + 80, joints.count, 24);
				for (u32 i = 0; i < joints.count; ++i, at += 24) {
					const auto a = joints[i]["bodyA"].Get<u32>("serialAndIndex");
					const auto b = joints[i]["bodyB"].Get<u32>("serialAndIndex");
					// "no body": the part hangs on whatever it gets attached to
					const bool open = !ragdoll && b == 0xFFFFFF;
					if (a >= bodies.count || (b >= bodies.count && !open) || joints[i]["constraintData"].IsNull()) {
						Fail("bad constraint");
					}
					out.Pointer(at, Constraint(joints[i]["constraintData"].Deref()));
					out.Set<u32>(at + 8, a);
					out.Set<u32>(at + 12, open ? 0x7FFFFFFF : b);
					out.Set<u8>(at + 16, static_cast<u8>(joints[i].Get<u16>("flags")));
				}

				const Array refs(s["referencedObjects"]);
				at = out.ArrayAt(root + 96, refs.count, 8);
				for (u32 i = 0; i < refs.count; ++i, at += 8) {
					if (!refs[i].IsNull()) {
						const auto o = refs[i].Deref();
						out.Pointer(at, o.Name().starts_with("hkp") ? Constraint(o) : Shape(o, 0));
					}
				}
				if (ragdoll) {
					Ragdoll(root, s, bodies.count);
				}
				return root;
			}

			void Ragdoll(std::size_t a_root, const View& s, u32 a_bodies)
			{
				if (s["skeleton"].IsNull()) {
					Fail("ragdoll without a skeleton");
				}
				const auto  k = s["skeleton"].Deref();
				const Array parents(k["parentIndices"]), bones(k["bones"]), pose(k["referencePose"]), map(s["boneToBodyMap"]);
				for (auto name : { "referenceFloats", "floatSlots", "localFrames", "partitions" }) {
					if (Array(k[name]).count) {
						Fail(std::string("ragdoll skeleton with ") + name);
					}
				}
				if (bones.count != parents.count || bones.count != pose.count || bones.count != map.count) {
					Fail("ragdoll skeleton does not fit together");
				}
				for (u32 i = 0; i < map.count; ++i) {
					const auto body = map[i].As<std::int32_t>();
					const auto parent = parents[i].As<std::int16_t>();
					if (body < -1 || body >= static_cast<std::int64_t>(a_bodies) || parent < -1 || parent >= static_cast<std::int64_t>(i)) {
						Fail("bad ragdoll bone");
					}
				}
				out.PlainArray(a_root + 128, map, 4);
				if (skeleton) {
					out.Pointer(a_root + 120, skeleton(k));
					return;
				}
				const auto at = out.Object("hkaSkeleton", 136);
				out.Pointer(a_root + 120, at);
				out.PlainArray(at + 24, parents, 2);
				auto to = out.ArrayAt(at + 40, bones.count, 16);  // names are never set
				for (u32 i = 0; i < bones.count; ++i, to += 16) {
					Move<u8>(to + 8, bones[i], "lockTranslation");
				}
				out.PlainArray(at + 56, pose, 48);
				for (auto empty : { 72, 88, 104, 120 }) {
					out.ArrayAt(at + empty, 0, 1);
				}
			}

			std::size_t Motor(const View& m)
			{
				if (auto it = done.find(m.offset); it != done.end()) {
					return it->second;
				}
				if (m.Name() != "hkpPositionConstraintMotor") {
					Fail("constraint motor not supported yet: " + m.Name());
				}
				const auto at = out.Object("hkpPositionConstraintMotor", 48);
				Move<u8>(at + 16, m, "type");
				out.Copy(at + 24, m.Raw(48) + 24, 24);
				done[m.offset] = at;
				return at;
			}

			// The atoms are the same in both games, apart from a damping factor the limits
			// got in Havok 2015 (always 1) and the layout around the hinge's motor and limit.
			std::size_t Constraint(const View& c)
			{
				if (auto it = done.find(c.offset); it != done.end()) {
					return it->second;
				}
				const bool  hinge = c.Name() == "hkpLimitedHingeConstraintData";
				const u32   size = hinge ? 304 : 416;
				if (!hinge && c.Name() != "hkpRagdollConstraintData") {
					Fail("constraint not supported yet: " + c.Name());
				}
				if (in.SizeOf(c.type) != size) {
					Fail("unexpected constraint size");
				}
				const auto* p = c.Raw(size);
				// The solver walks the atoms by type: each must be where it is expected.
				auto atom = [&](std::size_t a_at, u16 a_type) {
					u16 type;
					std::memcpy(&type, p + a_at, 2);
					if (type != a_type) {
						Fail("unexpected constraint atom");
					}
				};
				auto motor = [&](std::size_t a_to, std::size_t a_from) {
					u32 ref;
					std::memcpy(&ref, p + a_from, 4);
					if (ref) {
						auto& item = in.At(ref);
						out.Pointer(a_to, Motor({ &in, item.type, item.offset }));
					}
				};
				const auto at = out.Object(hinge ? "hkpLimitedHingeConstraintData" : "hkpRagdollConstraintData", size);
				done[c.offset] = at;
				out.Copy(at + 16, p + 16, 8);     // user data
				atom(32, 2);
				atom(176, 23);
				out.Copy(at + 32, p + 32, 160);   // transforms, stabilization
				if (hinge) {
					atom(192, 18);
					atom(224, 17);
					atom(240, 14);
					atom(272, 12);
					atom(288, 5);
					out.Copy(at + 192, p + 192, 4);   // motor; the solver offsets are 0 in files
					out.Copy(at + 204, p + 208, 4);   // target angle
					motor(at + 208, 200);
					out.Copy(at + 232, p + 224, 12);  // friction
					out.Copy(at + 248, p + 240, 4);   // limit: type, on, axis
					out.Copy(at + 252, p + 248, 12);  // angles, tau
					out.Copy(at + 264, p + 272, 3);   // free axis
					out.Copy(at + 280, p + 288, 16);  // ball socket
					return at;
				}
				atom(192, 19);
				atom(288, 17);
				atom(304, 15);
				atom(336, 16);
				atom(368, 16);
				atom(400, 5);
				out.Copy(at + 192, p + 192, 3);
				out.Copy(at + 208, p + 208, 48);  // target
				for (int i = 0; i < 3; ++i) {
					motor(at + 256 + i * 8, 256 + i * 8);
				}
				out.Copy(at + 288, p + 288, 12);  // friction
				for (auto limit : { 304, 336, 368 }) {
					out.Copy(at + limit, p + limit, 20);
				}
				// Distance to the solver's angle; the solver results are smaller in Havok 2014.
				out.Set<u16>(at + 342, 56);
				out.Copy(at + 400, p + 400, 16);  // ball socket
				return at;
			}

			template <class T>
			void Move(std::size_t a_to, const View& a_from, std::string_view a_name)
			{
				out.Set<T>(a_to, a_from.Get<T>(a_name));
			}

			// Set in .hkx files only; collision inside models has no names in either game.
			void Name(std::size_t a, const View& s)
			{
				if (const auto name = s["name"]; !name.IsNull()) {
					const Array text(name);
					const auto* p = text.Plain(1);
					if (text.count == 0 || p[text.count - 1] != 0) {
						Fail("bad string");
					}
					const auto to = out.Alloc(text.count);
					out.Copy(to, p, text.count);
					out.Local(a, to);
				}
			}

			void Material(std::size_t a, const View& m)
			{
				Name(a, m);
				if (!m["surfaceVelocity"].IsNull()) {
					Fail("surface velocity is not supported yet");
				}
				Move<u32>(a + 8, m, "isExclusive");
				Move<u32>(a + 12, m, "flags");
				Move<u8>(a + 16, m, "triggerType");
				Move<u8>(a + 17, m, "triggerManifoldTolerance");
				Move<u16>(a + 18, m, "dynamicFriction");
				Move<u16>(a + 20, m, "staticFriction");
				Move<u16>(a + 22, m, "restitution");
				Move<u8>(a + 24, m, "frictionCombinePolicy");
				Move<u8>(a + 25, m, "restitutionCombinePolicy");
				Move<u16>(a + 26, m, "weldingTolerance");
				Move<u32>(a + 28, m, "maxContactImpulse");
				Move<u32>(a + 32, m, "fractionOfClippedImpulseToApply");
				Move<u8>(a + 36, m, "massChangerCategory");
				Move<u16>(a + 38, m, "massChangerHeavyObjectFactor");
				Move<u16>(a + 40, m, "softContactForceFactor");
				Move<u16>(a + 42, m, "softContactDampFactor");
				Move<u8>(a + 44, m, "softContactSeperationVelocity");
				Move<u16>(a + 56, m, "disablingCollisionsBetweenCvxCvxDynamicObjectsDistance");
				Move<u64>(a + 64, m, "userData");
				Move<u8>(a + 72, m, "isShared");
			}

			void Body(std::size_t a, const View& b, u32 a_motion, u32 a_materials)
			{
				if (!b["localFrame"].IsNull()) {
					Fail("local frames are not supported yet");
				}
				if (b.Get<u16>("materialId") >= a_materials) {
					Fail("bad material index");
				}
				if (!b["shape"].IsNull()) {
					out.Pointer(a, Shape(b["shape"].Deref(), 0));
				}
				Name(a + 32, b);
				out.Set<u32>(a + 8, 0x7FFFFFFF);  // reserved body
				out.Set<u32>(a + 12, a_motion);
				Move<u8>(a + 16, b, "qualityId");
				Move<u16>(a + 18, b, "materialId");
				Move<u32>(a + 20, b, "collisionFilterInfo");
				Move<u32>(a + 24, b, "flags");
				Move<u32>(a + 28, b, "collisionLookAheadDistance");
				Move<u64>(a + 40, b, "userData");
				Move<Vec4>(a + 48, b, "position");
				Move<Vec4>(a + 64, b, "orientation");
			}

			void Motion(std::size_t a, const View& b, u32 a_props)
			{
				const auto type = b.Get<u8>("motionType");
				auto       mass = b.Get<float>("mass");
				const auto prop = b.Get<u16>("motionPropertiesId");
				const auto pos = b.Get<Vec4>("position");
				const auto ori = b.Get<Vec4>("orientation");
				if (prop != 0xFFFF && prop >= a_props) {
					Fail("bad motion properties index");
				}
				out.Set<u16>(a, prop);
				out.Set<u8>(a + 2, 1);             // may fall asleep
				out.Set<u32>(a + 12, 0x5F7FFFF0);  // no limit; same value as in Fallout 4's files
				out.Set<u32>(a + 16, 0x5F7FFFF0);
				Move<Vec4>(a + 80, b, "linearVelocity");
				Move<Vec4>(a + 96, b, "angularVelocity");
				if (type == 1) {  // keyframed: infinitely heavy
					out.Set(a + 8, 1.f);
					out.Set(a + 48, Vec4{ pos.x, pos.y, pos.z, 0 });
					out.Set(a + 64, ori);
					return;
				}
				if (type != 2) {
					Fail("unknown motion type");
				}
				const auto d = MassOf(b);
				if (!(mass > 0)) {
					mass = d.mass;
				}
				if (!(mass > 0) || !(d.mass > 0) || !(d.unit.x > 0) || !(d.unit.y > 0) || !(d.unit.z > 0)) {
					Fail("bad mass distribution");
				}
				out.Set(a + 4, 1 / mass);
				out.Set(a + 8, mass / d.mass);
				out.Set(a + 32, Vec4{ 1 / (d.unit.x * mass), 1 / (d.unit.y * mass), 1 / (d.unit.z * mass), 1 });
				const auto c = Rotate(ori, d.center);
				out.Set(a + 48, Vec4{ pos.x + c.x, pos.y + c.y, pos.z + c.z, 0 });
				out.Set(a + 64, Multiply(ori, d.axes));
			}

			struct Mass
			{
				Vec4  center;
				Vec4  unit;  // inertia for a mass of 1, along the axes below
				Vec4  axes;
				float mass;  // of the shape itself; its volume if it has no density
			};

			// Fallout 76 leaves most of this to the game, Fallout 4 wants it in the file.
			Mass MassOf(const View& b)
			{
				if (!b["massDistribution"].IsNull()) {
					const auto d = b["massDistribution"].Deref()["massDistribution"];
					const auto com = d.Get<Vec4>("centerOfMassAndVolume");
					return { com, d.Get<Vec4>("inertiaTensor"), d.Get<Vec4>("majorAxisSpace"), com.w };
				}
				if (b["shape"].IsNull()) {
					Fail("moving body without a shape");
				}
				const auto s = b["shape"].Deref();
				if (!s["properties"].IsNull()) {
					const Array e(s["properties"].Deref()["entries"]);
					for (u32 i = 0; i < e.count; ++i) {
						if (!e[i]["object"].IsNull() && e[i]["object"].Deref().Name() == "hknpShapeMassProperties") {
							return Unpack(e[i]["object"].Deref()["compressedMassProperties"]);
						}
					}
				}
				if (s.Name() != "hknpCapsuleShape") {
					Fail("moving body without a mass: " + s.Name());
				}
				// Two half spheres and a cylinder. The factor is the game's: it keeps ragdolls calm.
				const auto  p = s.Get<Vec4>("a"), q = s.Get<Vec4>("b");
				const auto  r = s.Get<float>("convexRadius");
				const Vec4  d{ q.x - p.x, q.y - p.y, q.z - p.z, 0 };
				const auto  length = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
				const auto  pi = std::numbers::pi_v<float>;
				const auto  tube = pi * r * r * length, ball = pi * r * r * r * 4 / 3, volume = tube + ball;
				const auto  t = tube / volume, u = ball / volume;
				const float along = 1.5f * r * r * (t / 2 + u * 0.4f);
				const float across = 1.5f * (t * (r * r / 4 + length * length / 12) + u * (r * r * 0.4f + length * length / 4 + length * r * 3 / 8));
				Vec4        axes{ 0, 0, 0, 1 };  // turns x into the direction of the capsule
				if (length > 0) {
					const float way = d.x < 0 ? -1.f : 1.f;
					axes = { 0, -d.z * way / length, d.y * way / length, 1 + d.x * way / length };
					const auto n = std::sqrt(axes.y * axes.y + axes.z * axes.z + axes.w * axes.w);
					axes = { 0, axes.y / n, axes.z / n, axes.w / n };
				}
				return { { (p.x + q.x) / 2, (p.y + q.y) / 2, (p.z + q.z) / 2, 0 }, { along, across, across, 0 }, axes, volume };
			}

			static Mass Unpack(const View& m)
			{
				const auto* raw = m.Raw(32);
				std::int16_t v[12];
				float        mass;
				std::memcpy(v, raw, 24);
				std::memcpy(&mass, raw + 24, 4);
				auto vector = [&](int a_at) {  // three numbers and their common exponent
					const auto scale = std::bit_cast<float>(static_cast<u32>(static_cast<u16>(v[a_at + 3])) << 16) * 65536;
					return Vec4{ v[a_at] * scale, v[a_at + 1] * scale, v[a_at + 2] * scale, 0 };
				};
				float q[4], n = 0;
				for (int i = 0; i < 4; ++i) {
					q[i] = (static_cast<float>(static_cast<u16>(v[8 + i])) - 32768) / 30000;
					n += q[i] * q[i];
				}
				n = std::sqrt(n);
				if (!(mass > 0) || !(n > 0.5f)) {
					Fail("bad mass properties");
				}
				const auto i = vector(4);
				return { vector(0), { i.x / mass, i.y / mass, i.z / mass, 0 }, { q[0] / n, q[1] / n, q[2] / n, q[3] / n }, mass };
			}

			std::size_t Shape(const View& s, int a_depth)
			{
				if (auto it = done.find(s.offset); it != done.end()) {
					return it->second;
				}
				if (a_depth > 8) {
					Fail("shapes nested too deeply");
				}
				const auto& n = s.Name();
				const auto  at = n == "hknpCompressedMeshShape" ? Mesh(s) :
				                 n == "hknpCompoundShape"       ? Compound(s, a_depth) :
				                 n == "hknpConvexPolytopeShape" ? Convex(s, "hknpConvexPolytopeShape", 80, true) :
				                 n == "hknpBoxShape"            ? Convex(s, "hknpConvexPolytopeShape", 80, true) :
				                 n == "hknpCapsuleShape"        ? Convex(s, "hknpCapsuleShape", 112, true) :
				                 n == "hknpConvexShape"         ? Convex(s, "hknpConvexShape", 64, false) :
				                 n == "hknpSphereShape"         ? Sphere(s) :
				                                                  (Fail("shape not supported yet: " + n), 0);
				done[s.offset] = at;
				return at;
			}

			void ShapeHead(std::size_t a, const View& s, u16 a_extraFlags)
			{
				out.Set<u16>(a + 16, s.Get<u16>("flags") | a_extraFlags);
				Move<u8>(a + 18, s, "numShapeKeyBits");
				const auto d = s.Get<u8>("dispatchType");
				if (d != 2 && d != 3) {
					Fail("unknown dispatch type");
				}
				out.Set<u8>(a + 19, d - 1);
				Move<u32>(a + 20, s, "convexRadius");
				Move<u64>(a + 24, s, "userData");
				if (!s["properties"].IsNull()) {
					out.Pointer(a + 32, Properties(s["properties"].Deref()));
				}
			}

			void CompositeHead(std::size_t a, const View& s)
			{
				ShapeHead(a, s, s.Name() == "hknpCompressedMeshShape" ? 512 : 0);
				// The edge welding map is optional; no original Fallout 4 file has one.
				out.Set<u32>(a + 48, 0xFFFFFFFF);
				out.ArrayAt(a + 56, 0, 2);
				out.ArrayAt(a + 72, 0, 2);
				Move<u32>(a + 88, s, "shapeTagCodecInfo");
			}

			std::size_t Properties(const View& p)
			{
				if (auto it = done.find(p.offset); it != done.end()) {
					return it->second;
				}
				const auto  at = out.Object("hkRefCountedProperties", 16);
				const Array e(p["entries"]);
				u32         used = 0;
				for (u32 i = 0; i < e.count; ++i) {
					used += !e[i]["object"].IsNull();
				}
				auto to = out.ArrayAt(at, used, 16);
				for (u32 i = 0; i < e.count; ++i) {
					if (e[i]["object"].IsNull()) {
						continue;
					}
					Move<u16>(to + 8, e[i], "key");
					Move<u16>(to + 10, e[i], "flags");
					const auto  o = e[i]["object"].Deref();
					std::size_t q;
					if (o.Name() == "hknpShapeMassProperties") {
						q = out.Object("hknpShapeMassProperties", 48);
						out.Copy(q + 16, o["compressedMassProperties"].Raw(32), 32);
					} else if (o.Name() == "hknpBSMaterialProperties") {
						q = out.Object("hknpBSMaterialProperties", 32);
						const Array m(o["MaterialA"]);
						auto        k = out.ArrayAt(q + 16, m.count, 24);
						for (u32 j = 0; j < m.count; ++j, k += 24) {
							Move<u32>(k + 16, m[j], "uiFilterInfo");
							Move<u32>(k + 20, m[j], "uiMaterialCRC");
						}
					} else {
						Fail("shape property not supported yet: " + o.Name());
					}
					out.Pointer(to, q);
					to += 16;
				}
				done[p.offset] = at;
				return at;
			}

			// hkRelArray: 16 bit count, 16 bit distance from the header to the elements
			void RelArray(std::size_t a_at, std::size_t a_to, const Array& a_from, u32 a_stride, u32 a_count)
			{
				if (a_count > 0xFFFF || a_to - a_at > 0xFFFF) {
					Fail("convex shape too large");
				}
				out.Set<u16>(a_at, static_cast<u16>(a_count));
				out.Set<u16>(a_at + 2, static_cast<u16>(a_to - a_at));
				out.Copy(a_to, a_from.Plain(a_stride), std::size_t{ a_from.count } * a_stride);
			}

			std::size_t Sphere(const View& s)
			{
				const Array verts(s["vertices"]);
				if (verts.count != 1) {
					Fail("sphere without a centre");
				}
				const auto at = out.Object("hknpSphereShape", 128);
				ShapeHead(at, s, 0);
				RelArray(at + 48, at + 64, verts, 16, 4);
				for (int i = 1; i < 4; ++i) {  // Fallout 4 stores the centre four times
					out.Copy(at + 64 + i * 16, verts.Plain(16), 16);
				}
				return at;
			}

			std::size_t Convex(const View& s, const char* a_class, u32 a_size, bool a_polytope)
			{
				const Array verts(s["vertices"]);
				if (verts.count % 4) {
					Fail("vertices are not padded");
				}
				std::size_t end = a_size + std::size_t{ verts.count } * 16;
				if (!a_polytope) {
					const auto at = out.Object(a_class, end);
					ShapeHead(at, s, 0);
					RelArray(at + 48, at + a_size, verts, 16, verts.count);
					return at;
				}
				const Array planes(s["planes"]), faces(s["faces"]), index(s["indices"]);
				const auto  padded = (std::max(planes.count, faces.count) + 3) & ~3u;
				const auto  facesAt = end + std::size_t{ padded } * 16;
				const auto  indexAt = (facesAt + std::size_t{ faces.count } * 4 + 15) & ~std::size_t{ 15 };
				const auto  at = out.Object(a_class, indexAt + index.count);
				ShapeHead(at, s, 0);
				RelArray(at + 48, at + a_size, verts, 16, verts.count);
				RelArray(at + 64, at + end, planes, 16, padded);
				for (auto i = planes.count; i < padded; ++i) {
					out.Set(at + end + std::size_t{ i } * 16, Vec4{ 0, 0, 0, -3.40282e38f });  // never the closest plane
				}
				RelArray(at + 68, at + facesAt, faces, 4, faces.count);
				RelArray(at + 72, at + indexAt, index, 1, index.count);
				for (u32 i = 0; i < faces.count; ++i) {
					if (faces[i].Get<u16>("firstIndex") + faces[i].Get<u8>("numIndices") > static_cast<int>(index.count)) {
						Fail("bad face");
					}
				}
				for (u32 i = 0; i < index.count; ++i) {
					if (index[i].As<u8>() >= verts.count) {
						Fail("bad vertex index");
					}
				}
				if (a_size == 112) {
					Move<Vec4>(at + 80, s, "a");
					Move<Vec4>(at + 96, s, "b");
				}
				return at;
			}

			void BitField(std::size_t a_at, const std::vector<u32>& a_words, u32 a_bits)
			{
				auto to = out.ArrayAt(a_at, static_cast<u32>(a_words.size()), 4);
				out.Copy(to, reinterpret_cast<const u8*>(a_words.data()), a_words.size() * 4);
				out.Set<u32>(a_at + 16, a_bits);
			}

			std::size_t Mesh(const View& s)
			{
				const auto at = out.Object("hknpCompressedMeshShape", 160);
				CompositeHead(at, s);
				if (s["data"].IsNull()) {
					Fail("mesh without data");
				}
				const auto d = s["data"].Deref();
				if (d.Name() != "hknpCompressedMeshShapeData") {
					Fail("unexpected mesh data " + d.Name());
				}
				const auto  t = d["meshTree"];
				const Array sections(t["sections"]), prims(t["primitives"]);
				const auto  maxKey = t.Get<u32>("maxKeyValue");
				const auto* p = prims.Plain(4);

				// A shape key is section << 8 | primitive << 1 | triangle.
				if (maxKey >= std::size_t{ sections.count } * 256) {
					Fail("bad key range");
				}
				const u32        quads = maxKey / 2 + 1;
				std::vector<u32> flat((quads + 31) / 32);
				for (u32 i = 0; i < sections.count; ++i) {
					const auto range = sections[i]["primitives"].Get<u32>("data");
					const auto first = range >> 8, n = range & 0xFF;
					if (first > prims.count || n > prims.count - first || n > 128) {
						Fail("bad primitive range");
					}
					for (u32 k = 0; k < n; ++k) {
						const auto* q = p + std::size_t{ first + k } * 4;
						const auto  bit = i * 128 + k;
						if (bit >= quads) {
							Fail("primitive outside the key range");
						}
						if (q[2] != q[3] && q[1] > q[3]) {
							flat[bit / 32] |= 1u << (bit % 32);
						}
					}
				}
				BitField(at + 104, flat, quads);

				const auto  inner = s["triangleIsInterior"]["storage"];
				const Array words(inner["words"]);
				const auto  bits = inner.Get<u32>("numBits");
				if (bits > std::size_t{ words.count } * 32) {
					Fail("bad bit field");
				}
				out.PlainArray(at + 128, words, 4);
				out.Set<u32>(at + 144, bits);
				out.Pointer(at + 96, MeshData(d, t, sections));
				return at;
			}

			std::size_t MeshData(const View& d, const View& t, const Array& a_sections)
			{
				const auto at = out.Object("hknpCompressedMeshShapeData", 208);
				const auto m = at + 16;
				out.PlainArray(m, Array(t["nodes"]), 5);
				out.Copy(m + 16, t["domain"].Raw(32), 32);
				Move<u32>(m + 48, t, "numPrimitiveKeys");
				Move<u32>(m + 52, t, "bitsPerKey");
				Move<u32>(m + 56, t, "maxKeyValue");

				const auto* raw = a_sections.Plain(96);
				const auto  to = out.ArrayAt(m + 64, a_sections.count, 96);
				for (u32 i = 0; i < a_sections.count; ++i) {
					const auto sec = to + std::size_t{ i } * 96;
					out.Copy(sec + 16, raw + std::size_t{ i } * 96 + 16, 80);  // all but the node array
					out.PlainArray(sec, Array(a_sections[i]["nodes"]), 4);
				}
				out.PlainArray(m + 80, Array(t["primitives"]), 4);
				out.PlainArray(m + 96, Array(t["sharedVerticesIndex"]), 2);
				out.PlainArray(m + 112, Array(t["packedVertices"]), 4);
				out.PlainArray(m + 128, Array(t["sharedVertices"]), 8);
				out.PlainArray(m + 144, Array(t["primitiveDataRuns"]), 4);
				out.PlainArray(at + 184, Array(d["simdTree"]["nodes"]), 112);
				return at;
			}

			std::size_t Compound(const View& s, int a_depth)
			{
				const auto at = out.Object("hknpDynamicCompoundShape", 208);
				CompositeHead(at, s);
				const auto  list = s["instances"];
				const Array e(list["elements"]);
				const auto* raw = e.Plain(128);
				auto        to = out.ArrayAt(at + 96, e.count, 128);
				Move<u32>(at + 112, list, "firstFree");
				for (u32 i = 0; i < e.count; ++i, to += 128) {
					out.Copy(to, raw + std::size_t{ i } * 128, 80);               // transform and scale
					out.Copy(to + 88, raw + std::size_t{ i } * 128 + 88, 4);     // tags
					const auto ref = in.Get<u32>(e.offset + std::size_t{ i } * 128 + 80);
					if (ref) {
						auto& item = in.At(ref);
						out.Pointer(to + 80, Shape({ &in, item.type, item.offset }, a_depth + 1));
					}
				}
				out.Copy(at + 128, s["aabb"].Raw(32), 32);
				out.Set<u8>(at + 160, 1);  // mutable, like every compound in Fallout 4
				if (s["boundingVolumeData"].IsNull()) {
					Fail("compound without a tree");
				}
				const auto d = s["boundingVolumeData"].Deref();
				if (d.Name() != "hknpDynamicCompoundShapeData") {
					Fail("unexpected compound data " + d.Name());
				}
				const auto tree = d["aabbTree"];
				const auto q = out.Object("hknpDynamicCompoundShapeData", 64);
				out.PlainArray(q + 16, Array(tree["nodes"]), 32);
				out.Copy(q + 32, tree.Raw(40) + 16, 24);  // first free, leaves, path, root
				out.Pointer(at + 192, q);
				return at;
			}

			const Tagfile& in;
			Packfile&      out;
			Done&          done;
			SkeletonMaker  skeleton;
		};
	}

	std::unique_ptr<Physics> Physics::Make(const Tagfile& a_in, Packfile& a_out, Done& a_done, SkeletonMaker a_skeleton)
	{
		return std::make_unique<PhysicsTranslator>(a_in, a_out, a_done, std::move(a_skeleton));
	}

	Bytes TranslateHavok(const std::uint8_t* a_data, std::size_t a_size)
	{
		const Tagfile in(a_data, a_size);
		Packfile      out;
		Physics::Done done;
		auto&         first = in.At(1);
		const View    root{ &in, first.type, first.offset };
		if (root.Name() != "hknpPhysicsSystemData" && root.Name() != "hknpRagdollData") {
			Fail("unexpected root " + root.Name());
		}
		PhysicsTranslator(in, out, done, {}).Object(root);
		return out.Finish(root.Name());
	}
}
