#include "HavokPhysics.h"
#include "Translate.h"

#include <cctype>
#include <cmath>
#include <deque>
#include <mutex>
#include <numbers>
#include <optional>

// Animations, skeletons and behaviours (.hkx). Both games use the same Havok classes; the
// file describes Fallout 76's layout itself, HavokClasses.inc holds Fallout 4's. So almost
// everything is copied member by member, by name. What was moved or renamed is in Special().
//
// One node exists only in Fallout 76: BSLocomotionBlendGenerator. It holds a walk, a jog
// and a run blend, each with animations for several directions, and picks and weighs them
// itself, from the speed and direction of the actor. Fallout 4 builds the same thing from
// plain blends (Locomotion()): a blend over Speed whose children are the walk, jog and run
// blends at the speed of their forward animation, each a cyclic blend over Direction with
// the animations at the direction they move in. Speed and direction come from the
// animations' root motion, so the graph needs to read them (FileReader).
namespace fo76
{
	using namespace havok;

	namespace
	{
		std::string Lower(std::string a_text)
		{
			for (auto& c : a_text) {
				c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			}
			return a_text;
		}

		// Where an animation of a graph is: animation names are relative to the project, the
		// folder above Behaviors.
		//   meshes\Actors\Scorched\Behaviors\MTBehavior.hkx, ..\Character\Animations\Walk.hkt
		//   -> meshes\Actors\Character\Animations\Walk.hkx
		std::string ClipPath(const std::string& a_graph, const std::string& a_clip)
		{
			auto slashes = [](std::string s) {
				std::ranges::replace(s, '/', '\\');
				return s;
			};
			const auto graph = slashes(a_graph);
			const auto at = Lower(graph).rfind("\\behaviors\\");
			if (at == std::string::npos || a_clip.empty()) {
				return {};
			}
			std::vector<std::string> parts;
			std::string              part;
			for (char c : graph.substr(0, at) + "\\" + slashes(a_clip) + "\\") {
				if (c != '\\') {
					part += c;
				} else if (part == "..") {
					if (parts.empty()) {
						return {};
					}
					parts.pop_back();
					part.clear();
				} else {
					if (!part.empty() && part != ".") {
						parts.push_back(part);
					}
					part.clear();
				}
			}
			std::string path;
			for (auto& p : parts) {
				path += (path.empty() ? "" : "\\") + p;
			}
			if (Lower(path).ends_with(".hkt")) {
				path.back() = 'x';  // the tool format's name; the game has the .hkx
			}
			return path;
		}

		// How an animation moves the actor: direction in degrees, clockwise from forward
		// like the Direction variable, and speed in units per second.
		struct Motion
		{
			float angle;
			float speed;
		};

		std::optional<Motion> ReadMotion(const Bytes& a_file)
		{
			if (!LooksLikeFo76Hkx(a_file.data(), a_file.size())) {
				return std::nullopt;
			}
			const Tagfile in(a_file.data(), a_file.size());
			for (u32 i = 1; i < in.Items(); ++i) {
				const auto& item = in.At(i);
				if (in.Name(item.type) != "hkaDefaultAnimatedReferenceFrame") {
					continue;
				}
				const View  frame{ &in, item.type, item.offset };
				const Array samples(frame["referenceFrameSamples"]);
				auto        vector = [&](const View& v) {
                    if (in.SizeOf(v.type) != 16) {
                        Fail("unexpected vector");
                    }
                    std::array<float, 4> f;
                    std::memcpy(f.data(), v.Raw(16), 16);
                    return f;
				};
				const auto duration = frame.Get<float>("duration");
				if (samples.count == 0 || !(duration > 0.0f)) {
					return std::nullopt;
				}
				// Forward is +Y and right is +X in every animation, also in those whose "forward"
				// says +X (Jersey Devil, radturkey: their walk forward moves along +Y as well).
				const auto up = vector(frame["up"]), end = vector(samples[samples.count - 1]);
				if (up[0] != 0.0f || up[1] != 0.0f || up[2] != 1.0f) {
					return std::nullopt;
				}
				const auto x = end[0], y = end[1];
				const auto speed = std::hypot(x, y) / duration;
				if (!(speed > 1.0f)) {
					return std::nullopt;  // standing still: no direction
				}
				auto angle = std::round(std::atan2(x, y) * 180.0f / std::numbers::pi_v<float> * 100.0f) / 100.0f;
				angle = angle < 0.0f ? angle + 360.0f : angle + 0.0f;  // + 0: no -0
				return Motion{ angle >= 360.0f ? angle - 360.0f : angle, speed };
			}
			return std::nullopt;
		}

		// Graphs of one actor share most animations; each is read once.
		std::optional<Motion> ClipMotion(const std::string& a_path, const FileReader& a_read)
		{
			static std::mutex                                   lock;
			static std::map<std::string, std::optional<Motion>> known;

			const auto key = Lower(a_path);
			{
				const std::scoped_lock guard(lock);
				if (const auto it = known.find(key); it != known.end()) {
					return it->second;
				}
			}
			std::optional<Motion> motion;
			try {
				if (Bytes file; a_read(a_path, file)) {
					motion = ReadMotion(file);
				}
			} catch (const std::exception&) {
			}
			const std::scoped_lock guard(lock);
			return known.emplace(key, motion).first->second;
		}

		// Direction from a name such as "SneakWalk045Ready", "WalkForwardLeft" or "RunBackward".
		std::optional<float> NamedAngle(const std::string& a_name)
		{
			const auto n = Lower(a_name);
			auto       digit = [&](std::size_t i) { return i < n.size() && std::isdigit(static_cast<unsigned char>(n[i])); };
			for (std::size_t i = 0; i + 3 <= n.size(); ++i) {
				if (digit(i) && digit(i + 1) && digit(i + 2) && !digit(i + 3) && (i == 0 || !digit(i - 1))) {
					if (const auto v = (n[i] - '0') * 100 + (n[i + 1] - '0') * 10 + (n[i + 2] - '0'); v < 360) {
						return static_cast<float>(v);
					}
				}
			}
			const bool forward = n.contains("forward") || n.contains("fwd") || n.contains("front");
			const bool back = n.contains("back") || n.contains("bwd");
			const bool left = n.contains("left"), right = n.contains("right");
			if ((forward && back) || (left && right) || !(forward || back || left || right)) {
				return std::nullopt;
			}
			return forward ? (left ? 315.0f : right ? 45.0f : 0.0f) :
			       back    ? (left ? 225.0f : right ? 135.0f : 180.0f) :
			       left    ? 270.0f :
			                 90.0f;
		}

		// hkClassMember::Type
		enum : u8
		{
			kVoid,
			kBool,
			kChar,
			kInt8,
			kUInt8,
			kInt16,
			kUInt16,
			kInt32,
			kUInt32,
			kInt64,
			kUInt64,
			kReal,
			kVector4,
			kQuaternion,
			kMatrix3,
			kRotation,
			kQsTransform,
			kMatrix4,
			kTransform,
			kPointer = 20,
			kArray = 22,
			kEnum = 24,
			kStruct,
			kCString = 29,
			kULong,
			kFlags,
			kHalf,
			kStringPtr
		};

		// Kinds of types in a tagfile
		enum : u32
		{
			kTagBool = 2,
			kTagString,
			kTagInt,
			kTagFloat,
			kTagPointer,
			kTagRecord,
			kTagArray
		};

		std::string ClassName(const std::string& a_tagName)
		{
			std::string out;
			for (char c : a_tagName) {
				if (c != ':') {
					out += c;
				}
			}
			return out;
		}

		class HkxTranslator
		{
		public:
			HkxTranslator(const Tagfile& a_in, const std::string& a_path, const FileReader& a_read) :
				in(a_in), path(a_path), read(a_read), physics(Physics::Make(a_in, out, done, [this](const View& s) { return Object(s); }))
			{}

			Bytes Run()
			{
				auto&      first = in.At(1);
				const View root{ &in, first.type, first.offset };
				if (root.Name() != "hkRootLevelContainer") {
					Fail("unexpected root " + root.Name());
				}
				// Before anything is written: the walk, jog and run blends change as well.
				for (u32 i = 1; i < in.Items(); ++i) {
					if (const auto& item = in.At(i); ClassName(in.Name(item.type)) == "BSLocomotionBlendGenerator") {
						Plan({ &in, item.type, item.offset });
					}
				}
				Object(root);
				while (!todo.empty()) {  // not recursive: behaviour graphs are deep
					const auto [at, cls, view] = todo.front();
					todo.pop_front();
					Structure(at, *cls, view, 0);
				}
				return out.Finish("hkRootLevelContainer");
			}

		private:
			static u32 SizeOf(u8 a_type, u8 a_sub, std::int16_t a_class)
			{
				switch (a_type) {
				case kBool:
				case kChar:
				case kInt8:
				case kUInt8:
					return 1;
				case kInt16:
				case kUInt16:
				case kHalf:
					return 2;
				case kInt32:
				case kUInt32:
				case kReal:
					return 4;
				case kInt64:
				case kUInt64:
				case kULong:
				case kPointer:
				case kCString:
				case kStringPtr:
					return 8;
				case kVector4:
				case kQuaternion:
				case kArray:
					return 16;
				case kMatrix3:
				case kRotation:
				case kQsTransform:
					return 48;
				case kMatrix4:
				case kTransform:
					return 64;
				case kEnum:
				case kFlags:
					return SizeOf(a_sub, 0, -1);
				case kStruct:
					return a_class < 0 ? 0 : ClassAt(a_class).size;
				default:
					return 0;
				}
			}

			// Physics is translated by its own code, with its own classes.
			static bool IsPhysics(const std::string& n)
			{
				return n.starts_with("hkp") || n == "hknpPhysicsSystemData" || n == "hknpRagdollData" ||
				       (n.starts_with("hknp") && n.ends_with("Shape"));
			}

			std::size_t Object(const View& o)
			{
				if (auto it = done.find(o.offset); it != done.end()) {
					return it->second;
				}
				if (IsPhysics(o.Name())) {
					return physics->Object(o);
				}
				auto name = ClassName(o.Name());
				// Modifiers without a counterpart become an empty list; that keeps the graph intact.
				if (name == "BSAssignBoneWeightsModifier" || (name == "BSLookAtModifier" && Array(o["dataSets"]).count == 0)) {
					const auto at = out.Object("hkbModifierList", FindClass("hkbModifierList")->size);
					done[o.offset] = at;
					String(at + Offset("hkbNode", "name"), o["name"]);
					out.Set<u8>(at + Offset("hkbModifier", "enable"), 1);
					out.ArrayAt(at + Offset("hkbModifierList", "modifiers"), 0, 8);
					Note(name == "BSLookAtModifier" ? "empty look-at modifier left out" : "bone weight modifier left out");
					return at;
				}
				if (name == "BSLocomotionBlendGenerator") {
					return Locomotion(o);
				}
				const auto* cls = FindClass(name);
				if (!cls || !cls->signature) {
					Fail("Fallout 4 does not know " + name);
				}
				const auto at = out.Object(name, cls->size);
				done[o.offset] = at;
				todo.push_back({ at, cls, o });
				return at;
			}

			static const ClassMember& MemberOf(std::string_view a_class, std::string_view a_member)
			{
				const auto* c = FindClass(a_class);
				for (u32 i = 0; c && i < c->members; ++i) {
					if (MembersOf(*c)[i].name == a_member) {
						return MembersOf(*c)[i];
					}
				}
				Fail("class table: no " + std::string(a_member));
			}

			static u32 Offset(std::string_view a_class, std::string_view a_member) { return MemberOf(a_class, a_member).offset; }

			static u32 SizeOf(std::string_view a_class) { return FindClass(a_class)->size; }

			// ---- BSLocomotionBlendGenerator

			struct Blend
			{
				std::vector<std::pair<View, float>> children;  // in order, with the value of the blend parameter for each
				std::int32_t                        variable;  // the blend parameter is bound to
				std::optional<float>                speed;     // of the forward animation (direction blends)
			};

			// Decides how a BSLocomotionBlendGenerator and its three blends are rebuilt.
			void Plan(const View& a_loco)
			{
				std::int32_t speed = -1, direction = -1;
				if (a_loco["variableBindingSet"].IsNull()) {
					Fail("locomotion blend without variables");
				}
				const Array bindings(a_loco["variableBindingSet"].Deref()["bindings"]);
				for (u32 i = 0; i < bindings.count; ++i) {
					const auto member = Text(bindings[i]["memberPath"]);
					auto&      to = member == "fSpeedParameter" ? speed : member == "fDirectionParameter" ? direction : (Fail("locomotion blend: binding " + member), speed);
					if (bindings[i].Get<u8>("bindingType") != 0) {
						Fail("locomotion blend: binding " + member);
					}
					to = bindings[i].Get<std::int32_t>("variableIndex");
				}
				if (speed < 0 || direction < 0) {
					Fail("locomotion blend: speed or direction not bound");
				}

				// Speeds if the animations do not tell: Fallout 4's human walk, jog and run
				constexpr std::array<std::pair<std::string_view, float>, 3> kModes{ { { "pWalkBlendGenerator", 80.0f }, { "pJogBlendGenerator", 225.0f }, { "pRunBlendGenerator", 370.0f } } };
				std::vector<std::pair<View, float>>                         modes;
				for (const auto& [member, guess] : kModes) {
					if (const auto p = a_loco[member]; !p.IsNull()) {
						modes.emplace_back(p.Deref(), PlanDirections(p.Deref(), direction).value_or(guess));
					}
				}
				std::ranges::stable_sort(modes, {}, [](const auto& m) { return m.second; });
				// Jog and run often share their animations, then they are one.
				Blend plan{ {}, speed, std::nullopt };
				for (const auto& m : modes) {
					if (plan.children.empty() || m.second > plan.children.back().second + 1.0f) {
						plan.children.push_back(m);
					}
				}
				if (plan.children.empty()) {
					Fail("locomotion blend without walk, jog or run");
				}
				speedBlends[a_loco.offset] = std::move(plan);
			}

			// Places the animations of a walk, jog or run blend at the direction they move in,
			// and returns the speed of the forward one.
			std::optional<float> PlanDirections(const View& a_blend, std::int32_t a_variable)
			{
				if (ClassName(a_blend.Name()) != "hkbBlenderGenerator") {
					Fail("locomotion blend: " + a_blend.Name() + " as walk, jog or run");
				}
				if (const auto it = directionBlends.find(a_blend.offset); it != directionBlends.end()) {
					if (it->second.variable != a_variable) {
						Fail("locomotion blend: two direction variables");
					}
					return it->second.speed;
				}
				const Array list(a_blend["children"]);
				if (list.count == 0 || a_blend.Get<u8>("subtractLastChild")) {
					Fail("locomotion blend: unexpected walk, jog or run blend");
				}
				struct Entry
				{
					View                 child;
					std::optional<float> angle, speed;
				};
				std::vector<Entry> entries;
				bool               named = false;
				for (u32 i = 0; i < list.count; ++i) {
					if (list[i].IsNull() || childWeights.contains(list[i].Deref().offset)) {
						Fail("locomotion blend: unexpected child");
					}
					Entry e{ list[i].Deref(), std::nullopt, std::nullopt };
					if (const auto g = e.child["generator"]; !g.IsNull()) {
						const auto gen = g.Deref();
						const auto clip = ClassName(gen.Name()) == "hkbClipGenerator" ? Text(gen["animationName"]) : "";
						if (const auto file = read && !path.empty() ? ClipPath(path, clip) : ""; !file.empty()) {
							if (const auto m = ClipMotion(file, read)) {
								e.angle = m->angle;
								e.speed = m->speed;
							}
						}
						if (!e.angle) {
							e.angle = NamedAngle(Text(gen["name"]));
							e.angle = e.angle ? e.angle : NamedAngle(clip.substr(clip.find_last_of("\\/") + 1));
							named = named || e.angle;
						}
					}
					entries.push_back(e);
				}
				const auto n = entries.size();
				if (std::ranges::any_of(entries, [](const auto& e) { return !e.angle; })) {
					Note("locomotion blend: directions unknown, spread evenly");
					for (std::size_t i = 0; i < n; ++i) {
						entries[i].angle = 360.0f * static_cast<float>(i) / static_cast<float>(n);
					}
				} else if (named) {
					Note("locomotion blend: directions taken from names");
				}

				// Eight-way blends hold two families, one facing forward (310 to 140 degrees
				// via 0) and one facing backward (130 to 320). Where they overlap the list
				// steps back by a few degrees: there the two swap places, so that the actor
				// turns around within those few degrees and the blend goes round once.
				auto step = [](float a_from, float a_to) { return std::fmod(a_to - a_from + 720.0f, 360.0f); };
				std::vector<float> at(n);
				for (std::size_t i = 0; i < n; ++i) {
					at[i] = *entries[i].angle;
				}
				if (n > 1) {
					auto  swapped = at;
					float round = 0.0f;
					bool  ok = true;
					for (std::size_t i = 0; i < n; ++i) {
						if (step(at[i], at[(i + 1) % n]) > 315.0f) {
							std::swap(swapped[i], swapped[(i + 1) % n]);
						}
					}
					for (std::size_t i = 0; i < n; ++i) {
						const auto s = step(swapped[i], swapped[(i + 1) % n]);
						ok = ok && s > 0.0f;
						round += s;
					}
					if (ok && std::abs(round - 360.0f) < 0.5f) {
						at = swapped;
					}
				}
				std::vector<std::size_t> order(n);
				for (std::size_t i = 0; i < n; ++i) {
					order[i] = i;
				}
				std::ranges::stable_sort(order, {}, [&](std::size_t i) { return at[i]; });

				Blend plan{ {}, a_variable, std::nullopt };
				float last = -1.0f, nearest = 360.0f;
				for (auto i : order) {
					// Values must differ; Direction runs from 0 to 1, clockwise.
					last = std::max(at[i] / 360.0f, last + 0.001f);
					plan.children.emplace_back(entries[i].child, last);
					// The forward animation sets the speed of the whole blend.
					if (const auto off = std::min(*entries[i].angle, 360.0f - *entries[i].angle); entries[i].speed && off < nearest) {
						nearest = off;
						plan.speed = entries[i].speed;
					}
				}
				if (last >= 1.0f) {
					Fail("locomotion blend: directions do not fit");
				}
				for (const auto& [child, value] : plan.children) {
					childWeights[child.offset] = value;
				}
				return (directionBlends[a_blend.offset] = std::move(plan)).speed;
			}

			// A binding set with one binding of a member to a variable.
			std::size_t Binding(const std::string& a_member, std::int32_t a_variable)
			{
				const auto at = out.Object("hkbVariableBindingSet", SizeOf("hkbVariableBindingSet"));
				const auto b = out.ArrayAt(at + Offset("hkbVariableBindingSet", "bindings"), 1, SizeOf("hkbVariableBindingSetBinding"));
				PutText(b + Offset("hkbVariableBindingSetBinding", "memberPath"), a_member);
				out.Set<std::int32_t>(b + Offset("hkbVariableBindingSetBinding", "variableIndex"), a_variable);
				out.Set<std::int8_t>(b + Offset("hkbVariableBindingSetBinding", "bitIndex"), -1);
				out.Set<std::int32_t>(at + Offset("hkbVariableBindingSet", "indexOfBindingToEnable"), -1);
				return at;
			}

			// The BSLocomotionBlendGenerator itself becomes a blend over speed.
			std::size_t Locomotion(const View& o)
			{
				const auto& plan = speedBlends.at(o.offset);
				const auto  at = out.Object("hkbBlenderGenerator", SizeOf("hkbBlenderGenerator"));
				done[o.offset] = at;
				Note("walk, jog and run blend rebuilt (switch speed and transition time not used)");
				out.Pointer(at + Offset("hkbBindable", "variableBindingSet"), Binding("blendParameter", plan.variable));
				Member(at + Offset("hkbNode", "userData"), MemberOf("hkbNode", "userData"), o["userData"], 0);
				String(at + Offset("hkbNode", "name"), o["name"]);
				out.Set<float>(at + Offset("hkbBlenderGenerator", "maxCyclicBlendParameter"), 1.0f);
				out.Set<std::int16_t>(at + Offset("hkbBlenderGenerator", "indexOfSyncMasterChild"), -1);
				out.Set<std::int16_t>(at + Offset("hkbBlenderGenerator", "flags"), 17);  // parametric, synchronised
				const auto list = out.ArrayAt(at + Offset("hkbBlenderGenerator", "children"), static_cast<u32>(plan.children.size()), 8);
				for (std::size_t i = 0; i < plan.children.size(); ++i) {
					const auto child = out.Object("hkbBlenderGeneratorChild", SizeOf("hkbBlenderGeneratorChild"));
					out.Pointer(child + Offset("hkbBlenderGeneratorChild", "generator"), Object(plan.children[i].first));
					out.Set<float>(child + Offset("hkbBlenderGeneratorChild", "weight"), plan.children[i].second);
					out.Set<float>(child + Offset("hkbBlenderGeneratorChild", "worldFromModelWeight"), 1.0f);
					out.Pointer(list + 8 * i, child);
				}
				return at;
			}

			void Note(const std::string& a_what)
			{
				if (note.find(a_what) == std::string::npos) {
					note += (note.empty() ? "" : "; ") + a_what;
				}
			}

			static std::string Text(const View& s)
			{
				if (s.IsNull()) {
					return {};
				}
				const Array text(s);
				return { reinterpret_cast<const char*>(text.Plain(1)), text.count ? text.count - 1 : 0 };
			}

			void PutText(std::size_t a, const std::string& a_text)
			{
				const auto to = out.Alloc(a_text.size() + 1);
				out.Copy(to, reinterpret_cast<const u8*>(a_text.data()), a_text.size());
				out.Local(a, to);
			}

			void String(std::size_t a, const View& s)
			{
				if (s.IsNull()) {
					return;
				}
				const Array text(s);
				const auto* p = text.Plain(1);
				if (text.count == 0 || p[text.count - 1] != 0) {
					Fail("bad string");
				}
				const auto to = out.Alloc(text.count);
				out.Copy(to, p, text.count);
				out.Local(a, to);
			}

			void Reference(std::size_t a, const View& p)
			{
				if (!p.IsNull()) {
					out.Pointer(a, Object(p.Deref()));
				}
			}

			void Integer(std::size_t a, u32 a_size, const View& s)
			{
				const auto   from = in.SizeOf(s.type);
				const auto   kind = in.Format(s.type);
				std::int64_t v = 0;
				switch (from) {
				case 1:
					v = kind & 0x200 ? in.Get<std::int8_t>(s.offset) : in.Get<u8>(s.offset);
					break;
				case 2:
					v = kind & 0x200 ? in.Get<std::int16_t>(s.offset) : in.Get<u16>(s.offset);
					break;
				case 4:
					v = kind & 0x200 ? in.Get<std::int32_t>(s.offset) : std::int64_t{ in.Get<u32>(s.offset) };
					break;
				case 8:
					v = in.Get<std::int64_t>(s.offset);
					break;
				default:
					Fail("bad integer size: " + s.Name());
				}
				if (a_size < from && a_size < 8) {
					const auto bits = a_size * 8;
					if (v >= std::int64_t{ 1 } << bits || v < -(std::int64_t{ 1 } << (bits - 1))) {
						Fail("value does not fit: " + s.Name());
					}
				}
				out.Copy(a, reinterpret_cast<const u8*>(&v), a_size);
			}

			void Value(std::size_t a, u8 a_type, u8 a_sub, std::int16_t a_class, View s, int a_depth)
			{
				if (a_depth > 24 || ++steps > 50'000'000) {
					Fail("nested too deeply");
				}
				auto kind = in.Format(s.type) & 31;
				// Wrappers such as hkAssetRefPtr, hknpBodyId or hkEnum around a single value
				for (int i = 0; kind == kTagRecord && i < 8 && (a_type < kVector4 || a_type == kPointer || a_type >= kCString || a_type == kEnum); ++i) {
					auto& m = in.First(s.type);
					s = { &in, m.type, s.offset + m.offset };
					kind = in.Format(s.type) & 31;
				}
				const auto size = SizeOf(a_type, a_sub, a_class);
				auto       expect = [&](bool a_ok) {
                    if (!a_ok) {
                        Fail("type changed: " + s.Name());
                    }
				};
				switch (a_type) {
				case kBool:
				case kChar:
				case kInt8:
				case kUInt8:
				case kInt16:
				case kUInt16:
				case kInt32:
				case kUInt32:
				case kInt64:
				case kUInt64:
				case kULong:
				case kEnum:
				case kFlags:
					expect(kind == kTagInt || kind == kTagBool);
					Integer(a, size, s);
					break;
				case kReal:
				case kHalf:
				case kVector4:
				case kQuaternion:
				case kMatrix3:
				case kRotation:
				case kQsTransform:
				case kMatrix4:
				case kTransform:
					expect(in.SizeOf(s.type) == size && kind != kTagPointer && kind != kTagString);
					out.Copy(a, s.Raw(size), size);
					break;
				case kPointer:
					expect(kind == kTagPointer);
					Reference(a, s);
					break;
				case kCString:
				case kStringPtr:
					expect(kind == kTagString);
					String(a, s);
					break;
				case kStruct:
					expect(kind == kTagRecord && a_class >= 0);
					Structure(a, ClassAt(a_class), s, a_depth + 1);
					break;
				case kArray:
					expect(kind == kTagArray && !(in.Format(s.type) & 0x20));
					List(a, a_sub, a_class, s, a_depth);
					break;
				default:
					Fail("member type not supported yet");
				}
			}

			void List(std::size_t a, u8 a_sub, std::int16_t a_class, const View& s, int a_depth)
			{
				const Array list(s);
				const auto  size = SizeOf(a_sub, 0, a_class);
				if (size == 0) {
					if (list.count) {
						Fail("list type not supported yet: " + s.Name());
					}
					out.ArrayAt(a, 0, 1);
					return;
				}
				const auto  count = static_cast<u32>(list.count - Dropped(a_class, list, list.count));
				auto        to = out.ArrayAt(a, count, size);
				const bool  plain = a_sub <= kUInt64 || a_sub == kULong || a_sub == kHalf;
				if (list.count && plain && list.stride == size && (in.Format(list.type) & 31) != kTagRecord) {
					out.Copy(to, list.Plain(size), std::size_t{ list.count } * size);  // animation data
					return;
				}
				for (u32 i = 0; i < list.count; ++i) {
					if (count == list.count || !Drop(a_class, list[i])) {
						Value(to, a_sub, 0, a_class, list[i], a_depth + 1);
						to += size;
					}
				}
			}

			// List entries Fallout 4 has no use for.
			bool Drop(std::int16_t a_class, const View& e)
			{
				const std::string_view cls = ClassAt(a_class).name;
				if (cls == "hkRootLevelContainerNamedVariant" && Text(e["className"]).starts_with("hcl")) {
					Note("cloth simulation left out");
					return true;
				}
				if (cls == "hkbVariableBindingSetBinding" && Text(e["memberPath"]) == "DataSetVariable") {
					Note("look-at sets: only the first is used");
					return true;
				}
				return false;
			}

			u32 Dropped(std::int16_t a_class, const Array& a_list, u32 a_until)
			{
				u32 n = 0;
				if (a_class >= 0 && (ClassAt(a_class).name == std::string_view("hkRootLevelContainerNamedVariant") ||
										ClassAt(a_class).name == std::string_view("hkbVariableBindingSetBinding"))) {
					for (u32 i = 0; i < a_until && i < a_list.count; ++i) {
						n += Drop(a_class, a_list[i]);
					}
				}
				return n;
			}

			void Structure(std::size_t a, const ClassInfo& c, const View& s, int a_depth)
			{
				if (c.parent >= 0) {
					Structure(a, ClassAt(c.parent), s, a_depth);
				}
				const auto* m = MembersOf(c);
				for (u32 i = 0; i < c.members; ++i, ++m) {
					if (Special(a, c, *m, s, a_depth)) {
						continue;
					}
					if (const auto* from = in.Search(s.type, m->name)) {
						Member(a + m->offset, *m, { &in, from->type, s.offset + from->offset }, a_depth);
					} else {
						Fail(std::string("no value for ") + c.name + "." + m->name);
					}
				}
			}

			void Member(std::size_t a, const ClassMember& m, const View& s, int a_depth)
			{
				if (m.length == 0) {
					Value(a, m.type, m.sub, m.cls, s, a_depth);
					return;
				}
				const auto format = in.Format(s.type);
				if ((format & 0x3F) != (kTagArray | 0x20) || format >> 8 != m.length) {
					Fail(std::string("fixed list changed: ") + m.name);
				}
				const auto type = in.Sub(s.type);
				const auto from = in.SizeOf(type), size = SizeOf(m.type, m.sub, m.cls);
				for (u32 i = 0; i < m.length; ++i) {
					Value(a + std::size_t{ i } * size, m.type, m.sub, m.cls, { &in, type, s.offset + std::size_t{ i } * from }, a_depth);
				}
			}

			// Members that are stored elsewhere in Fallout 76.
			bool Special(std::size_t a, const ClassInfo& c, const ClassMember& m, const View& s, int a_depth)
			{
				const std::string_view cls = c.name, name = m.name;
				const auto             at = a + m.offset;
				// Walk, jog and run blends of a BSLocomotionBlendGenerator: by direction
				if (const auto it = directionBlends.find(s.offset); it != directionBlends.end() && (cls == "hkbBindable" || cls == "hkbBlenderGenerator")) {
					const auto& plan = it->second;
					if (name == "variableBindingSet") {
						out.Pointer(at, Binding("blendParameter", plan.variable));
					} else if (name == "flags") {
						out.Set<std::int16_t>(at, 49);  // parametric, cyclic, synchronised
					} else if (name == "blendParameter" || name == "minCyclicBlendParameter") {
						out.Set<float>(at, 0.0f);
					} else if (name == "maxCyclicBlendParameter") {
						out.Set<float>(at, 1.0f);
					} else if (name == "indexOfSyncMasterChild") {
						out.Set<std::int16_t>(at, -1);
					} else if (name == "children") {
						const auto list = out.ArrayAt(at, static_cast<u32>(plan.children.size()), 8);
						for (std::size_t i = 0; i < plan.children.size(); ++i) {
							out.Pointer(list + 8 * i, Object(plan.children[i].first));
						}
					} else {
						return false;
					}
					return true;
				}
				if (cls == "hkbBlenderGeneratorChild" && name == "weight") {
					if (const auto it = childWeights.find(s.offset); it != childWeights.end()) {
						out.Set<float>(at, it->second);
						return true;
					}
				}
				if (cls == "hkbClipGenerator") {
					if (name == "animationBundleName") {
						return true;
					}
					if (name == "animationBindingIndex") {
						out.Set<std::int16_t>(at, -1);
						return true;
					}
					if (name == "animationName" && s[name].IsNull()) {
						PutText(at, {});  // every Fallout 4 clip has a name
						return true;
					}
				} else if (cls == "hkbBehaviorReferenceGenerator") {
					// Fallout 4 turns "MTBehavior.hkx" into the graph name "MTBehavior.hkb"; without
					// the extension it does not find the graph.
					if (const auto path = name == "behaviorName" ? Text(s[name]) : ""; !path.empty() && !path.ends_with(".hkx")) {
						PutText(at, path + ".hkx");
						return true;
					}
				} else if (cls == "hkbProjectStringData") {
					if (name == "animationFilenames") {
						out.ArrayAt(at, 0, 8);
						return true;
					}
				} else if (cls == "hkbLayer") {
					if (const auto b = s["blendingControlData"]; const auto* from = in.Search(b.type, m.name)) {
						Member(at, m, { &in, from->type, b.offset + from->offset }, a_depth);
						return true;
					}
				} else if (cls == "hkbFootIkGains") {
					if (name == "ankleOrientationGain") {
						Member(at, m, s["ankleRotationGain"], a_depth);
						return true;
					}
				} else if (cls == "hkbRigidBodySetup") {
					if (name == "shapeSetup") {
						// Never filled in; these are the values all Fallout 4 characters have.
						const Array profiles(s["collisionShapeProfiles"]);
						if (profiles.count) {
							Fail("collision shape profiles are not supported yet");
						}
						out.Set(at + Offset("hkbShapeSetup", "capsuleHeight"), 1.7f);
						out.Set(at + Offset("hkbShapeSetup", "capsuleRadius"), 0.4f);
						return true;
					}
				} else if (cls == "hkbCharacterData") {
					const std::string_view want = name == "footIkDriverInfo" ? "hkbFootIkDriverInfo" :
					                              name == "handIkDriverInfo" ? "hkbHandIkDriverInfo" :
					                              name == "mirroredSkeletonInfo" ? "hkbMirroredSkeletonInfo" :
					                                                               "";
					if (!want.empty()) {
						const Array sheets(s["propertySheets"]);
						for (u32 i = 0; i < sheets.count; ++i) {
							if (!sheets[i].IsNull() && sheets[i].Deref().Name() == want) {
								Reference(at, sheets[i]);
							}
						}
						return true;
					}
					return name == "aiControlDriverInfo";
				} else if (cls == "BSLookAtModifier") {
					if (!in.Search(s.type, m.name)) {
						const Array sets(s["dataSets"]);
						if (sets.count > 1) {
							Note("look-at sets: only the first is used");
						}
						Member(at, m, sets[0][m.name], a_depth);
						return true;
					}
				} else if (cls == "hkbVariableBindingSetBinding") {
					if (name == "memberPath") {
						const auto path = Text(s[name]);
						if (constexpr std::string_view old = "blendingControlData/"; path.starts_with(old)) {
							PutText(at, path.substr(old.size()));
							return true;
						}
					}
				} else if (cls == "hkbVariableBindingSet") {
					if (name == "indexOfBindingToEnable") {
						const auto  index = s.Get<std::int32_t>(name);
						const Array list(s["bindings"]);
						out.Set<std::int32_t>(at, index < 0 ? index : index - static_cast<std::int32_t>(Dropped(Class("hkbVariableBindingSetBinding"), list, index)));
						return true;
					}
				}
				return false;
			}

			static std::int16_t Class(std::string_view a_name) { return static_cast<std::int16_t>(FindClass(a_name) - &ClassAt(0)); }

			struct Job
			{
				std::size_t      at;
				const ClassInfo* cls;
				View             view;
			};

			const Tagfile&           in;
			const std::string&       path;  // of this file, below Data
			const FileReader&        read;
			Packfile                 out;
			Physics::Done            done;
			std::unique_ptr<Physics> physics;
			std::deque<Job>          todo;
			std::size_t              steps{ 0 };

			std::map<std::size_t, Blend> speedBlends;      // by tagfile offset of the BSLocomotionBlendGenerator
			std::map<std::size_t, Blend> directionBlends;  // by tagfile offset of its walk, jog or run blend
			std::map<std::size_t, float> childWeights;     // by tagfile offset of their children

		public:
			std::string note;
		};
	}

	bool LooksLikeFo76Hkx(const std::uint8_t* a_data, std::size_t a_size)
	{
		return a_size >= 24 && std::memcmp(a_data + 4, "TAG0", 4) == 0 && std::memcmp(a_data + 12, "SDKV20150100", 12) == 0;
	}

	Result TranslateHkx(const Bytes& a_in, Bytes& a_out, std::string& a_why, const std::string& a_path, const FileReader& a_read)
	{
		if (!LooksLikeFo76Hkx(a_in.data(), a_in.size())) {
			return Result::kNotFo76;
		}
		try {
			const Tagfile in(a_in.data(), a_in.size());
			HkxTranslator t(in, a_path, a_read);
			a_out = t.Run();
			a_why = t.note;
			return Result::kTranslated;
		} catch (const std::exception& e) {
			a_why = e.what();
			return Result::kUnsupported;
		}
	}
}
