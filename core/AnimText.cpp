// Meshes\AnimTextData: what the game knows about animations without opening them
// (length, root motion, events, speeds). Fallout 4 accepts newer versions without
// complaint and then misreads them, so every newer file has to be rewritten.
#include "Binary.h"

#include <algorithm>
#include <cstdlib>
#include <string_view>

namespace fo76
{
	namespace
	{
		constexpr std::uint32_t kMaxCount = 1'000'000;

		std::uint32_t Count(Reader& a_in)
		{
			const auto n = a_in.Get<std::uint32_t>();
			if (n > kMaxCount || n > a_in.Left()) {
				throw std::runtime_error("bad count");
			}
			return n;
		}

		// One length byte that includes the terminating zero, 0 for an empty string.
		std::string Text(Reader& a_in) { return a_in.Str(a_in.Get<std::uint8_t>()); }

		void PutText(Writer& a_out, const std::string& a_s)
		{
			a_out.Put(static_cast<std::uint8_t>(a_s.size()));
			a_out.Raw(a_s.data(), a_s.size());
		}

		void Copy(Reader& a_in, Writer& a_out, std::size_t a_n) { a_out.Raw(a_in.Take(a_n), a_n); }
		void CopyText(Reader& a_in, Writer& a_out) { PutText(a_out, Text(a_in)); }

		std::uint32_t CopyCount(Reader& a_in, Writer& a_out)
		{
			const auto n = Count(a_in);
			a_out.Put(n);
			return n;
		}

		// "CoreBehavior.hkb/Idle" -> "Idle": Fallout 4 names nodes without their graph.
		std::string Node(const std::string& a_path)
		{
			const auto at = a_path.rfind('/');
			return at == std::string::npos ? a_path : a_path.substr(at + 1);
		}

		void Header(Writer& a_out, std::string_view a_text) { a_out.Raw(a_text.data(), a_text.size()); }

		// V5 -> V4: events lost their second string.
		void Offsets(Reader& a_in, Writer& a_out)
		{
			Header(a_out, "V4\n");
			CopyText(a_in, a_out);  // behaviour graph
			for (auto n = CopyCount(a_in, a_out); n; --n) {
				CopyText(a_in, a_out);  // clip
				CopyText(a_in, a_out);  // animation
			}
			for (auto n = CopyCount(a_in, a_out); n; --n) {
				CopyText(a_in, a_out);  // animation
				Copy(a_in, a_out, 4);   // duration
				for (auto k = CopyCount(a_in, a_out); k; --k) {
					Copy(a_in, a_out, 16);  // time, translation
				}
				for (auto k = CopyCount(a_in, a_out); k; --k) {
					Copy(a_in, a_out, 20);  // time, rotation
				}
				for (auto k = CopyCount(a_in, a_out); k; --k) {
					Copy(a_in, a_out, 4);   // time
					CopyText(a_in, a_out);  // event
					Text(a_in);             // payload
				}
			}
		}

		// V8 -> V4
		void Clips(Reader& a_in, Writer& a_out)
		{
			Header(a_out, "V4\n");
			CopyText(a_in, a_out);
			for (auto n = CopyCount(a_in, a_out); n; --n) {
				PutText(a_out, Node(Text(a_in)));
				CopyText(a_in, a_out);  // animation
				Text(a_in);             // variable bound to the speed
				auto       speed = a_in.Get<float>();
				const auto start = a_in.Get<float>();
				const auto end = a_in.Get<float>();
				const auto mirrored = a_in.Get<std::uint8_t>();
				const auto dynamic = a_in.Get<std::uint8_t>();
				a_in.Get<std::uint8_t>();  // looping
				const auto user = a_in.Get<std::uint8_t>();
				if (user && speed == 0.0f) {
					speed = 1.0f;  // Fallout 4 writes 1 for clips whose time a graph controls
				}
				a_out.Put(speed);
				a_out.Put(start);
				a_out.Put(end);
				a_out.Put(mirrored);
				a_out.Put(dynamic);
				for (auto k = CopyCount(a_in, a_out); k; --k) {
					CopyText(a_in, a_out);  // event
					Text(a_in);             // payload
					Copy(a_in, a_out, 5);   // time, relative to the end
				}
			}
			// Behind this: pose matchers, look-at and more, unknown to Fallout 4.
		}

		// A text file with one value per line.
		class Lines
		{
		public:
			explicit Lines(Reader& a_in) : in(a_in) {}

			std::string Str()
			{
				std::string s;
				for (char c; (c = static_cast<char>(in.Get<std::uint8_t>())) != '\n';) {
					s += c;
				}
				while (!s.empty() && s.back() == '\r') {
					s.pop_back();
				}
				return s;
			}

			long Int()
			{
				const auto s = Str();
				char*      end = nullptr;
				const auto v = std::strtol(s.c_str(), &end, 10);
				if (s.empty() || *end) {
					throw std::runtime_error("number expected");
				}
				return v;
			}

			std::vector<std::string> List(int a_width = 1)
			{
				const auto n = Int();
				if (n < 0 || static_cast<unsigned long>(n) > in.Left()) {
					throw std::runtime_error("bad count");
				}
				std::vector<std::string> v;
				for (auto i = n * a_width; i > 0; --i) {
					v.push_back(Str());
				}
				return v;
			}

		private:
			Reader& in;
		};

		// V7 -> V2: which clips an event starts.
		void Events(Reader& a_in, Writer& a_out)
		{
			Lines       in(a_in);
			const auto  graph = in.Str();
			const auto  parent = in.Str();
			std::string body;
			std::size_t count = 0;
			for (auto n = in.Int(); n > 0; --n) {
				const auto name = in.Str();
				in.Str();  // payload
				in.Int();
				in.Str();  // state machine
				in.Str();  // variable that picks the state
				in.Int();
				const bool partial = in.Int() != 0;
				const bool global = in.Int() != 0;
				const auto clips = in.List();
				in.List(2);  // events on entering, with payload
				in.List(2);  // events on leaving
				const auto on = in.List();  // variables set while the state is active
				in.List();
				in.Str();
				in.Str();
				in.Int();
				in.Int();
				in.Str();
				in.Str();
				in.Int();
				in.Int();
				in.List();
				in.List();
				// Fallout 76 also lists plain states; Fallout 4 knows only events.
				if (clips.empty() || name.find(".hkb/") != std::string::npos) {
					continue;
				}
				const bool driven = std::ranges::find(on, "bAnimationDriven") != on.end();
				body += name + (partial && !global && !driven ? "\n1\n" : "\n0\n") + std::to_string(clips.size()) + '\n';
				for (auto& c : clips) {
					body += Node(c) + '\n';
				}
				++count;
			}
			Header(a_out, "V2\n" + graph + '\n' + parent + '\n' + std::to_string(count) + '\n' + body);
		}

		constexpr std::string_view kPassThrough = "PassThroughSpeedContourName";

		// One speed contour. False if it is a kind Fallout 4 does not have (nothing written).
		bool Contour(Reader& a_in, Writer& a_out, int a_depth)
		{
			if (a_depth > 64) {
				throw std::runtime_error("nested too deeply");
			}
			const auto kind = Text(a_in);
			const std::string_view type(kind.data(), kind.empty() ? 0 : kind.size() - 1);
			Writer     own;
			PutText(own, kind);
			bool known = true;
			if (type == "IndividualClipAnimationSpeedContour") {
				Copy(a_in, own, 12);
				CopyText(a_in, own);
				Copy(a_in, own, 4);
			} else if (type == "CollectionAnimationSpeedContourName") {
				Writer        children;
				std::uint32_t kept = 0;
				for (auto n = Count(a_in); n; --n) {
					kept += Contour(a_in, children, a_depth + 1);
				}
				own.Put(kept);
				own.Raw(children.out.data(), children.out.size());
				Copy(a_in, own, 1);
			} else if (type == "SpeedSampledAnimationSpeedContour") {
				Copy(a_in, own, 20);
				for (auto n = CopyCount(a_in, own); n; --n) {
					Copy(a_in, own, 4);
					Copy(a_in, own, std::size_t{ 8 } * CopyCount(a_in, own));
				}
				Copy(a_in, own, std::size_t{ 8 } * CopyCount(a_in, own));
				Copy(a_in, own, 1);
			} else if (type == kPassThrough) {
				known = false;
			} else {
				throw std::runtime_error("unknown speed contour " + std::string(type));
			}
			CopyText(a_in, own);  // event
			CopyText(a_in, own);  // variable
			Copy(a_in, own, 8);   // its value, speed
			if (known) {
				a_out.Raw(own.out.data(), own.out.size());
			}
			return known;
		}

		// Same version in both games, but Fallout 76 has one more kind of contour.
		void Speeds(Reader& a_in, Writer& a_out)
		{
			a_out.Put(a_in.Get<std::uint32_t>());
			Writer        body;
			std::uint32_t kept = 0;
			for (auto n = Count(a_in); n; --n) {
				const auto name = Text(a_in);
				Writer     one;
				if (Contour(a_in, one, 0)) {
					PutText(body, name);
					body.Raw(one.out.data(), one.out.size());
					++kept;
				}
			}
			a_out.Put(kept);
			a_out.Raw(body.out.data(), body.out.size());
		}

		struct Format
		{
			int old, now;  // highest version Fallout 4 writes, version this code reads
			void (*translate)(Reader&, Writer&);
		};

		// In the order of AnimText.
		constexpr Format kFormats[]{ { 4, 5, Offsets }, { 4, 8, Clips }, { 2, 7, Events } };
	}

	Result TranslateAnimText(AnimText a_kind, const Bytes& a_in, Bytes& a_out, std::string& a_why)
	{
		try {
			Reader in(a_in.data(), a_in.size());
			Writer out;
			if (a_kind == AnimText::kSpeeds) {
				const std::string_view all(reinterpret_cast<const char*>(a_in.data()), a_in.size());
				if (all.find(kPassThrough) == std::string_view::npos) {
					return Result::kNotFo76;
				}
				if (Reader(a_in.data(), a_in.size()).Get<std::uint32_t>() != 6) {
					a_why = "unknown version of the speed data";
					return Result::kUnsupported;
				}
				Speeds(in, out);
			} else {
				if (a_in.size() < 3 || a_in[0] != 'V') {
					return Result::kNotFo76;
				}
				const auto& format = kFormats[static_cast<int>(a_kind)];
				const auto  line = Lines(in).Str();
				const auto  version = std::atoi(line.c_str() + 1);
				if (version <= format.old) {
					return Result::kNotFo76;
				}
				if (version != format.now) {
					a_why = "unknown version " + line;
					return Result::kUnsupported;
				}
				format.translate(in, out);
				// The graph this is about: the only name in here that a person can read.
				Reader again(a_in.data(), a_in.size());
				Lines  lines(again);
				lines.Str();
				a_why = a_kind == AnimText::kEvents ? lines.Str() : std::string(Text(again).c_str());
			}
			a_out = std::move(out.out);
			return Result::kTranslated;
		} catch (const std::exception& e) {
			a_why = e.what();
			return Result::kUnsupported;
		}
	}
}
