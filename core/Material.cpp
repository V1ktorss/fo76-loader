#include "Binary.h"

// BGSM: Fallout 76 writes versions above 2 (22 in all samples), Fallout 4 reads 2.
// Field order follows the author's own fo76_to_fo4_material.py.
namespace fo76
{
	namespace
	{
		// Texture strings are stored with a trailing NUL.
		std::string GetTex(Reader& r)
		{
			auto s = r.Str32();
			while (!s.empty() && s.back() == '\0') {
				s.pop_back();
			}
			return s;
		}

		void PutTex(Writer& w, const std::string& a_s) { w.Str32(a_s + '\0'); }

		// foo_r.dds or foo_l.dds -> foo_s.dds, the Fallout 4 specular/gloss map
		std::string SpecularFor(const std::string& a_path)
		{
			auto low = Lower(a_path);
			if (low.starts_with("textures\\")) {
				low.erase(0, 9);
			}
			if (low.ends_with("_r.dds") || low.ends_with("_l.dds") || low.ends_with("_d.dds")) {
				return low.substr(0, low.size() - 6) + "_s.dds";
			}
			return {};
		}
	}

	bool LooksLikeFo76Material(const std::uint8_t* a_data, std::size_t a_size)
	{
		std::uint32_t version;
		if (a_size < 8 || std::memcmp(a_data, "BGSM", 4) != 0) {
			return false;
		}
		std::memcpy(&version, a_data + 4, 4);
		return version > 2;
	}

	static void TranslateMaterialImpl(const Bytes& a_in, Bytes& a_out, const TextureExists& a_exists, const SpecularMaker& a_make)
	{
		Reader r(a_in.data(), a_in.size());
		Writer w;
		r.Take(4);
		const auto v = r.Get<std::uint32_t>();
		if (v < 17 || v > 22) {
			throw std::runtime_error("material version " + std::to_string(v) + " not supported yet");
		}
		auto copy = [&](std::size_t a_n) { w.Raw(r.Take(a_n), a_n); };

		w.Raw("BGSM", 4);
		w.Put(std::uint32_t{ 2 });
		copy(4 + 5 * 4);  // tiling, UV offset and scale, alpha
		copy(9 + 1);      // blend mode, alpha test reference
		copy(11);         // alpha test .. refraction falloff
		copy(4);          // refraction power
		r.Take(1);        // depth bias, Fallout 76 only
		w.Put(std::uint8_t{ 0 });  // environment mapping
		w.Put(1.f);                // environment mask scale
		copy(1);                   // greyscale to palette colour
		r.Take(1);                 // write mask, Fallout 76 only

		const auto diffuse = GetTex(r), normal = GetTex(r), smoothSpec = GetTex(r), grey = GetTex(r);
		const auto glow = GetTex(r), wrinkles = GetTex(r), specular = GetTex(r), lighting = GetTex(r);
		GetTex(r);  // flow
		GetTex(r);  // distance field alpha

		// Fallout 4 wants one _s map where Fallout 76 has _r and _l. Use it if the
		// game has one, else build it; otherwise leave the slot empty and switch specular off, so a
		// missing texture does not turn the object purple.
		std::string spec;
		for (auto& c : { smoothSpec, specular, lighting, diffuse }) {
			if (auto s = SpecularFor(c); !s.empty() && a_exists && a_exists(s)) {
				spec = s;
				break;
			}
		}

		if (spec.empty() && !lighting.empty() && a_make) {
			spec = a_make(specular, lighting);
		}

		PutTex(w, diffuse);
		PutTex(w, normal);
		PutTex(w, spec);
		PutTex(w, grey);
		PutTex(w, "");  // environment map
		PutTex(w, glow);
		PutTex(w, "");  // inner layer
		PutTex(w, wrinkles);
		PutTex(w, "");  // displacement

		copy(1);                    // editor alpha reference
		r.Take(3 + 12 + 4 + 4);     // translucency, Fallout 76 only
		w.Put(std::uint8_t{ 0 });   // rim lighting
		w.Put(2.f);
		w.Put(0.f);                 // back light power
		w.Put(std::uint8_t{ 0 });   // subsurface lighting
		w.Put(0.3f);

		const auto specOn = r.Get<std::uint8_t>();
		w.Put(static_cast<std::uint8_t>(specOn && !spec.empty()));
		copy(12 + 4 + 4);  // specular colour, multiplier, smoothness
		copy(4 + 3 * 4);   // fresnel, wetness spec scale / power / min
		w.Put(-1.f);       // wetness environment scale
		copy(8);           // wetness fresnel, metalness
		r.Take(1 + 1 + 4);  // PBR, porosity

		GetTex(r);      // root material: a Fallout 76 template Fallout 4 does not have
		PutTex(w, "");
		copy(1);  // anisotropic
		const auto emit = r.Get<std::uint8_t>();
		w.Put(emit);
		if (emit) {
			copy(12);
		}
		copy(4 + 1 + 1);      // emissive multiplier, model space normals, external emittance
		r.Take(4 + 1 + 12);   // luminance, adaptive emissive
		w.Put(std::uint8_t{ 0 });  // back lighting
		copy(5);                   // shadow and visibility switches
		copy(1);                   // glow map
		w.Put(std::uint16_t{ 0 });  // environment window, eye
		copy(1 + 12);               // hair
		copy(4);                    // tree, facegen, skin tint, tessellate
		for (float f : { -0.5f, 10.f, 1.f, 1.f, 0.f }) {  // displacement, tessellation
			w.Put(f);
		}
		copy(4 + 1);  // greyscale scale, skew specular alpha
		if (r.Get<std::uint8_t>()) {
			r.Take(12);  // terrain
		}
		if (r.Left() != 0) {
			throw std::runtime_error("leftover bytes in material");
		}
		a_out = std::move(w.out);
	}

	Result TranslateMaterial(const Bytes& a_in, Bytes& a_out, std::string& a_why, const TextureExists& a_exists, const SpecularMaker& a_make)
	{
		if (!LooksLikeFo76Material(a_in.data(), a_in.size())) {
			return Result::kNotFo76;
		}
		try {
			TranslateMaterialImpl(a_in, a_out, a_exists, a_make);
			return Result::kTranslated;
		} catch (const std::exception& e) {
			a_why = e.what();
			return Result::kUnsupported;
		}
	}
}
