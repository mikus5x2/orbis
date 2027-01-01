#include "orbis_draw.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <numbers>

#define STB_TRUETYPE_IMPLEMENTATION
#include "third_party/stb/stb_truetype.h"

namespace orbis
{
	namespace
	{
		struct FontBuild
		{
			std::vector<unsigned char> data;
			std::vector<int> codepoints;
			std::vector<stbtt_packedchar> packed;
			Font font;
		};

		std::vector<unsigned char> readFile(const char* path)
		{
			std::ifstream file(path, std::ios::binary | std::ios::ate);
			if (!file)
				return {};

			const std::streamsize length = file.tellg();
			if (length <= 0)
				return {};

			std::vector<unsigned char> data(static_cast<std::size_t>(length));
			file.seekg(0);
			if (!file.read(reinterpret_cast<char*>(data.data()), length))
				return {};

			return data;
		}

		constexpr int kAsciiFirst = Font::Kerning::first;
		constexpr int kAsciiCount = Font::Kerning::count;
		constexpr int kOversample = 2;
		constexpr int kPadding = 1;
		constexpr int kReservedRows = 2;
		constexpr int kShadowSize = 32;
		constexpr int kGlowSize = 33;
		constexpr int kMinAtlasSize = 256;
		constexpr int kMaxAtlasSize = 4096;

		void bakeCorners(unsigned char* pixels, int stride)
		{
			for (int radius = 1; radius <= detail::maxBakedRadius; ++radius)
			{
				auto* tile = pixels + detail::cornerColumn(radius);
				const int segments = std::max(3, radius / 2 + 1);
				const float step = std::numbers::pi_v<float> * 0.5f / segments;
				const float scale = 1.0f / std::cos(step * 0.5f);
				Vec2 normals[detail::maxBakedRadius / 2 + 1];
				for (int i = 0; i < segments; ++i)
				{
					const float angle = (i + 0.5f) * step;
					normals[i] = { std::cos(angle), std::sin(angle) };
				}
				for (int y = 0; y <= radius; ++y)
				{
					for (int x = 0; x <= radius; ++x)
					{
						const float dx = std::max(0.0f, radius - x - 0.5f);
						const float dy = std::max(0.0f, radius - y - 0.5f);
						float distance = 0;
						for (int i = 0; i < segments; ++i)
							distance = std::max(distance, dx * normals[i].x + dy * normals[i].y);
						const float alpha = std::clamp(radius + 0.5f - distance * scale, 0.0f, 1.0f);
						tile[y * stride + x] = static_cast<unsigned char>(alpha * 255 + 0.5f);
					}
				}
			}
		}

		void bakeShadow(unsigned char* pixels, int stride)
		{
			float ramp[kShadowSize];
			for (int i = 0; i < kShadowSize; ++i)
			{
				const float t = static_cast<float>(i) / (kShadowSize - 1);
				ramp[i] = 0.5f + 0.5f * std::erf((t - 0.5f) * 4.2426407f);
			}
			for (int y = 0; y < kShadowSize; ++y)
				for (int x = 0; x < kShadowSize; ++x)
					pixels[y * stride + x] = static_cast<unsigned char>(255 * ramp[x] * ramp[y] + 0.5f);
		}

		void bakeGlow(unsigned char* pixels, int stride)
		{
			constexpr int center = kGlowSize / 2;
			float weights[kGlowSize];
			for (int i = 0; i < kGlowSize; ++i)
			{
				const float t = static_cast<float>(i - center) / center;
				weights[i] = std::exp2(-4.0f * t * t);
			}
			for (int y = 0; y < kGlowSize; ++y)
				for (int x = 0; x < kGlowSize; ++x)
				{
					const float alpha = std::max(0.0f, (16 * weights[x] * weights[y] - 1) / 15);
					pixels[y * stride + x] = static_cast<unsigned char>(255 * alpha + 0.5f);
				}
		}

		Vec2 inkCenterOffset(const stbtt_packedchar& glyph, const unsigned char* bitmap, int stride, float scale, Vec2& size)
		{
			int left = glyph.x1;
			int top = glyph.y1;
			int right = glyph.x0;
			int bottom = glyph.y0;
			for (int y = glyph.y0; y < glyph.y1; ++y)
			{
				const auto* row = bitmap + y * stride;
				int start = glyph.x0;
				while (start < glyph.x1 && !row[start])
					++start;
				if (start == glyph.x1)
					continue;
				int end = glyph.x1;
				while (!row[end - 1])
					--end;
				left = std::min(left, start);
				right = std::max(right, end);
				top = std::min(top, y);
				bottom = y + 1;
			}

			if (left >= right)
			{
				size = {};
				return {};
			}
			const float halfPixel = 0.5f / (scale * kOversample);
			return {
				(left + right - glyph.x0 - glyph.x1) * halfPixel,
				(top + bottom - glyph.y0 - glyph.y1) * halfPixel
			};
		}

		void buildKerning(FontBuild& build, const stbtt_fontinfo& info, float scale)
		{
			if (!info.kern && !info.gpos)
				return;

			int glyphs[kAsciiCount]{};
			for (int codepoint : build.codepoints)
				if (codepoint >= kAsciiFirst && codepoint < kAsciiFirst + kAsciiCount)
					glyphs[codepoint - kAsciiFirst] = stbtt_FindGlyphIndex(&info, codepoint);

			std::shared_ptr<Font::Kerning> table;
			for (int left = 0; left < kAsciiCount; ++left)
			{
				if (!glyphs[left])
					continue;
				for (int right = 0; right < kAsciiCount; ++right)
				{
					if (!glyphs[right])
						continue;
					const int adjustment = stbtt_GetGlyphKernAdvance(&info, glyphs[left], glyphs[right]);
					if (!adjustment)
						continue;
					if (!table)
						table = std::make_shared<Font::Kerning>();
					table->pairs[left][right] = adjustment * scale;
				}
			}
			build.font.kerning = std::move(table);
		}

		bool prepareFont(FontBuild& build, const FontSource& source, float scale)
		{
			if (!source.path || source.size <= 0.0f)
				return false;

			build.data = readFile(source.path);
			if (build.data.empty())
				return false;

			const int offset = stbtt_GetFontOffsetForIndex(build.data.data(), 0);
			stbtt_fontinfo info{};
			if (offset < 0 || !stbtt_InitFont(&info, build.data.data(), offset))
				return false;

			if (source.codepoints.empty())
			{
				build.codepoints.reserve(kAsciiCount);
				for (int i = 0; i < kAsciiCount; ++i)
					build.codepoints.push_back(kAsciiFirst + i);
			}
			else
			{
				build.codepoints.reserve(source.codepoints.size());
				for (std::uint32_t codepoint : source.codepoints)
				{
					if (codepoint > 0x10FFFFu)
						return false;
					build.codepoints.push_back(static_cast<int>(codepoint));
				}
			}

			int ascent = 0;
			int descent = 0;
			int lineGap = 0;
			stbtt_GetFontVMetrics(&info, &ascent, &descent, &lineGap);
			const float fontScale = stbtt_ScaleForPixelHeight(&info, source.size * scale) / scale;

			buildKerning(build, info, fontScale);
			build.font.size = source.size;
			build.font.ascent = static_cast<float>(ascent) * fontScale;
			build.font.descent = static_cast<float>(descent) * fontScale;
			build.font.lineGap = static_cast<float>(lineGap) * fontScale;
			build.font.lineHeight = build.font.ascent - build.font.descent + build.font.lineGap;
			build.packed.resize(build.codepoints.size());
			return true;
		}
	}

	FontAtlas loadFontAtlas(const std::vector<FontSource>& sources, float scale)
	{
		if (sources.empty() || scale <= 0.0f)
			return {};

		std::vector<FontBuild> builds;
		builds.reserve(sources.size());
		for (const FontSource& source : sources)
		{
			FontBuild build;
			if (!prepareFont(build, source, scale))
				return {};
			builds.push_back(std::move(build));
		}

		std::vector<unsigned char> bitmap;
		int atlasSize = 0;
		stbrp_rect tile{};
		tile.w = kShadowSize + kGlowSize + 3 * kPadding;
		static_assert(detail::cornerColumn(detail::maxBakedRadius + 1) <= kShadowSize + kGlowSize + kPadding);
		tile.h = std::max(kShadowSize, kGlowSize) + 3 * kPadding + detail::maxBakedRadius + 1;
		for (int candidate = kMinAtlasSize; candidate <= kMaxAtlasSize; candidate *= 2)
		{
			bitmap.assign(static_cast<std::size_t>(candidate) * candidate, 0);
			stbtt_pack_context context{};
			if (!stbtt_PackBegin(&context, bitmap.data(), candidate, candidate - kReservedRows,
				candidate, kPadding, nullptr))
				continue;

			stbtt_PackSetOversampling(&context, kOversample, kOversample);
			bool packedAll = true;
			for (FontBuild& build : builds)
			{
				stbtt_pack_range range{};
				range.font_size = build.font.size * scale;
				range.array_of_unicode_codepoints = build.codepoints.data();
				range.num_chars = static_cast<int>(build.codepoints.size());
				range.chardata_for_range = build.packed.data();
				if (!stbtt_PackFontRanges(&context, build.data.data(), 0, &range, 1))
				{
					packedAll = false;
					break;
				}
			}
			if (packedAll)
				stbtt_PackFontRangesPackRects(&context, &tile, 1);
			stbtt_PackEnd(&context);

			if (packedAll)
			{
				atlasSize = candidate;
				break;
			}
		}

		if (atlasSize == 0)
			return {};

		int atlasHeight = atlasSize;
		if (!tile.was_packed)
		{
			tile.x = 0;
			tile.y = atlasSize - kReservedRows;
			atlasHeight += tile.h;
			bitmap.resize(static_cast<std::size_t>(atlasSize) * atlasHeight);
		}
		const int shadowX = tile.x + kPadding;
		const int shadowY = tile.y + kPadding;
		bakeShadow(bitmap.data() + shadowY * atlasSize + shadowX, atlasSize);
		const int glowX = shadowX + kShadowSize + kPadding;
		bakeGlow(bitmap.data() + shadowY * atlasSize + glowX, atlasSize);
		const int cornerY = shadowY + std::max(kShadowSize, kGlowSize) + kPadding;
		bakeCorners(bitmap.data() + cornerY * atlasSize + shadowX, atlasSize);
		const std::size_t whiteStart = static_cast<std::size_t>(atlasHeight - kReservedRows) * atlasSize;
		FontAtlas atlas;
		atlas.image.width = static_cast<std::uint32_t>(atlasSize);
		atlas.image.height = static_cast<std::uint32_t>(atlasHeight);
		atlas.image.pixels.resize(bitmap.size() * 4, 255);
		for (std::size_t i = 0; i < whiteStart; ++i)
			atlas.image.pixels[i * 4 + 3] = bitmap[i];

		const float invSize = 1.0f / static_cast<float>(atlasSize);
		const float invHeight = 1.0f / static_cast<float>(atlasHeight);
		const float invScale = 1.0f / scale;
		atlas.whiteUv = { invSize, static_cast<float>(atlasHeight - 1) * invHeight };
		atlas.cornerUv = { shadowX * invSize, cornerY * invHeight, invSize, invHeight };
		atlas.shadowUv = { (shadowX + 0.5f) * invSize, (shadowY + 0.5f) * invHeight,
			(kShadowSize - 1) * invSize, (kShadowSize - 1) * invHeight };
		atlas.glowUv = { (glowX + 0.5f) * invSize, (shadowY + 0.5f) * invHeight,
			(kGlowSize - 1) * invSize, (kGlowSize - 1) * invHeight };
		atlas.fonts.reserve(builds.size());
		for (FontBuild& build : builds)
		{
			atlas.fonts.push_back(std::move(build.font));
			Font& font = atlas.fonts.back();
			font.glyphs.reserve(build.codepoints.size());
			for (std::size_t i = 0; i < build.codepoints.size(); ++i)
			{
				const stbtt_packedchar& packedChar = build.packed[i];
				Glyph glyph;
				glyph.codepoint = static_cast<std::uint32_t>(build.codepoints[i]);
				glyph.uv = {
					static_cast<float>(packedChar.x0) * invSize,
					static_cast<float>(packedChar.y0) * invHeight,
					static_cast<float>(packedChar.x1 - packedChar.x0) * invSize,
					static_cast<float>(packedChar.y1 - packedChar.y0) * invHeight
				};
				glyph.offset = { packedChar.xoff * invScale, packedChar.yoff * invScale };
				glyph.size = {
					(packedChar.xoff2 - packedChar.xoff) * invScale,
					(packedChar.yoff2 - packedChar.yoff) * invScale
				};
				glyph.advance = packedChar.xadvance * invScale;
				glyph.inkCenterOffset = inkCenterOffset(packedChar, bitmap.data(), atlasSize, scale, glyph.size);
				font.glyphs.push_back(glyph);
			}
			std::sort(font.glyphs.begin(), font.glyphs.end(),
				[](const Glyph& a, const Glyph& b) noexcept { return a.codepoint < b.codepoint; });
		}

		return atlas;
	}
}
