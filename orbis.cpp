#include "orbis.h"
#include "orbis_draw.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <type_traits>
#include <cmath>
#include <memory_resource>
#include <numbers>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace orbis
{
	namespace
	{
		constexpr std::size_t kKeyStateCount = 256;
		constexpr std::uint64_t kAnimationRetention = 120;
		constexpr Id kIdSeed = 14695981039346656037ull;
		constexpr Id kIdPrime = 1099511628211ull;
		constexpr std::uint64_t kWindowDragTag = 0x64726167u;
		constexpr std::uint64_t kWindowResizeTag = 0x72657369u;
		constexpr Id kInteractionTag = 0x32bc6e7109d4fa85ull;
		constexpr Id kTabTag = 0x81d0a592bfc3674eull;

		struct IdHash
		{
			std::size_t operator()(Id id) const noexcept
			{
				const Id mixed = id * 0x9E3779B97F4A7C15ull;
				return static_cast<std::size_t>(mixed ^ (mixed >> 32));
			}
		};

		Color mix(Color a, Color b, float t) noexcept
		{
			if (t <= 0) return a;
			if (t >= 1) return b;
			return { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t,
				a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t };
		}

		float approach(float value, bool on, float dt, float duration) noexcept
		{
			if (duration <= 0 || value == float(on))
				return float(on);
			const float step = dt / duration;
			return on ? std::min(1.0f, value + step) : std::max(0.0f, value - step);
		}

		Id hashBytes(Id seed, const void* data, std::size_t size) noexcept
		{
			const auto* bytes = static_cast<const unsigned char*>(data);
			Id hash = seed;
			while (size >= 4)
			{
				hash = (hash ^ bytes[0]) * kIdPrime;
				hash = (hash ^ bytes[1]) * kIdPrime;
				hash = (hash ^ bytes[2]) * kIdPrime;
				hash = (hash ^ bytes[3]) * kIdPrime;
				bytes += 4;
				size -= 4;
			}
			for (std::size_t i = 0; i < size; ++i)
				hash = (hash ^ bytes[i]) * kIdPrime;
			return hash;
		}

		std::uint32_t decodeMultibyte(std::string_view text, std::size_t& index, std::uint32_t lead) noexcept
		{
			const auto byteAt = [&](std::size_t offset) noexcept -> std::uint32_t
			{
				return offset < text.size() ? static_cast<unsigned char>(text[offset]) : 0u;
			};

			if ((lead & 0xE0u) == 0xC0u && lead >= 0xC2u)
			{
				const std::uint32_t b1 = byteAt(index + 1);
				if ((b1 & 0xC0u) == 0x80u)
				{
					index += 2;
					return ((lead & 0x1Fu) << 6) | (b1 & 0x3Fu);
				}
			}
			else if ((lead & 0xF0u) == 0xE0u)
			{
				const std::uint32_t b1 = byteAt(index + 1);
				const std::uint32_t b2 = byteAt(index + 2);
				if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u)
				{
					const std::uint32_t codepoint = ((lead & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
					if (codepoint >= 0x800u && (codepoint < 0xD800u || codepoint > 0xDFFFu))
					{
						index += 3;
						return codepoint;
					}
				}
			}
			else if ((lead & 0xF8u) == 0xF0u)
			{
				const std::uint32_t b1 = byteAt(index + 1);
				const std::uint32_t b2 = byteAt(index + 2);
				const std::uint32_t b3 = byteAt(index + 3);
				if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u && (b3 & 0xC0u) == 0x80u)
				{
					const std::uint32_t codepoint = ((lead & 0x07u) << 18) | ((b1 & 0x3Fu) << 12)
						| ((b2 & 0x3Fu) << 6) | (b3 & 0x3Fu);
					if (codepoint >= 0x10000u && codepoint <= 0x10FFFFu)
					{
						index += 4;
						return codepoint;
					}
				}
			}

			++index;
			return 0xFFFDu;
		}

		std::uint32_t decodeUtf8(std::string_view text, std::size_t& index) noexcept
		{
			const auto lead = static_cast<unsigned char>(text[index]);
			if (lead >= 0x80u)
				return decodeMultibyte(text, index, lead);
			++index;
			return lead;
		}

		const Glyph* findGlyph(const Font& font, std::uint32_t codepoint) noexcept
		{
			const auto it = std::lower_bound(
				font.glyphs.begin(), font.glyphs.end(), codepoint,
				[](const Glyph& glyph, std::uint32_t value) noexcept { return glyph.codepoint < value; });
			if (it == font.glyphs.end() || it->codepoint != codepoint)
				return nullptr;
			return &*it;
		}

		const Glyph* findFallbackGlyph(const Font& font) noexcept
		{
			if (const Glyph* replacement = findGlyph(font, 0xFFFDu))
				return replacement;
			return findGlyph(font, '?');
		}

		struct GlyphLookup
		{
			const Font& font;
			const std::size_t directCount = std::min<std::size_t>(font.glyphs.size(), Font::Kerning::count);
			const Glyph* lastIndirect = nullptr;
			std::optional<const Glyph*> fallback{};

			float adjustment(std::uint32_t left, std::uint32_t right) const noexcept
			{
				left -= Font::Kerning::first;
				right -= Font::Kerning::first;
				if (font.kerning && left < Font::Kerning::count && right < Font::Kerning::count)
					return font.kerning->pairs[left][right];
				return 0.0f;
			}

			float advance(const Glyph& glyph, std::string_view text, std::size_t next) const noexcept
			{
				if (!font.kerning || next >= text.size())
					return glyph.advance;
				return glyph.advance + adjustment(glyph.codepoint, static_cast<unsigned char>(text[next]));
			}

			const Glyph* lookupOther(std::uint32_t codepoint)
			{
				if (lastIndirect && lastIndirect->codepoint == codepoint)
					return lastIndirect;
				lastIndirect = findGlyph(font, codepoint);
				if (lastIndirect)
					return lastIndirect;
				if (!fallback)
					fallback = findFallbackGlyph(font);
				return *fallback;
			}

			const Glyph* operator()(std::uint32_t codepoint)
			{
				const auto index = codepoint - Font::Kerning::first;
				if (index < directCount && font.glyphs[index].codepoint == codepoint)
					return &font.glyphs[index];
				return lookupOther(codepoint);
			}
		};

		bool pixelAligned(Rect rect) noexcept
		{
#if defined(_M_X64) || defined(__SSE2__)
			const __m128 values = _mm_setr_ps(rect.x, rect.y, rect.width, rect.height);
			return _mm_movemask_ps(_mm_cmpeq_ps(values, _mm_cvtepi32_ps(_mm_cvttps_epi32(values)))) == 15;
#else
			return rect.x == std::trunc(rect.x) && rect.y == std::trunc(rect.y) &&
				rect.width == std::trunc(rect.width) && rect.height == std::trunc(rect.height);
#endif
		}

		std::uint32_t packColor(Color color) noexcept
		{
#if defined(_M_X64) || defined(__SSE2__)
			const __m128 rgba = _mm_setr_ps(color.r, color.g, color.b, color.a);
			const __m128 clamped = _mm_min_ps(_mm_max_ps(rgba, _mm_setzero_ps()), _mm_set1_ps(1.0f));
			const __m128i channels = _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(clamped, _mm_set1_ps(255)), _mm_set1_ps(0.5f)));
			const __m128i words = _mm_packs_epi32(channels, channels);
			return _mm_cvtsi128_si32(_mm_packus_epi16(words, words));
#else
			return color.packed();
#endif
		}

		Rect snapRect(Rect rect) noexcept
		{
			const float left = std::round(rect.x);
			const float top = std::round(rect.y);
			const float right = std::round(rect.right());
			const float bottom = std::round(rect.bottom());
			return { left, top, right - left, bottom - top };
		}

		float snapThickness(float thickness) noexcept
		{
			return std::max(1.0f, std::round(thickness));
		}

		Vec2 snapLinePoint(Vec2 point, float thickness) noexcept
		{
			const float half = thickness * 0.5f;
			return { std::floor(point.x - half) + half, std::floor(point.y - half) + half };
		}

		bool commandsSortedByZ(const std::vector<DrawCommand>& commands) noexcept
		{
			for (std::size_t i = 1; i < commands.size(); ++i)
			{
				if (commands[i].z < commands[i - 1].z)
					return false;
			}
			return true;
		}

		void stableSortCommandsByZ(std::vector<DrawCommand>& commands, std::vector<DrawCommand>& scratch)
		{
			const std::size_t count = commands.size();
			if (count < 2)
				return;

			scratch.resize(count);
			std::vector<DrawCommand>* source = &commands;
			std::vector<DrawCommand>* destination = &scratch;
			for (std::size_t width = 1; width < count; width *= 2)
			{
				for (std::size_t left = 0; left < count; left += width * 2)
				{
					const std::size_t middle = std::min(left + width, count);
					const std::size_t right = std::min(left + width * 2, count);
					std::size_t i = left;
					std::size_t j = middle;
					std::size_t k = left;
					while (i < middle && j < right)
					{
						if ((*source)[j].z < (*source)[i].z)
							(*destination)[k++] = (*source)[j++];
						else
							(*destination)[k++] = (*source)[i++];
					}
					while (i < middle)
						(*destination)[k++] = (*source)[i++];
					while (j < right)
						(*destination)[k++] = (*source)[j++];
				}
				std::swap(source, destination);
			}
			if (source != &commands)
				commands.swap(scratch);
		}
	}

	void appendUtf8(std::string& output, std::uint32_t codepoint)
	{
		if (codepoint < 0x80u)
		{
			output.push_back(static_cast<char>(codepoint));
		}
		else if (codepoint < 0x800u)
		{
			output.push_back(static_cast<char>(0xC0u | (codepoint >> 6)));
			output.push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
		}
		else if (codepoint < 0x10000u)
		{
			output.push_back(static_cast<char>(0xE0u | (codepoint >> 12)));
			output.push_back(static_cast<char>(0x80u | ((codepoint >> 6) & 0x3Fu)));
			output.push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
		}
		else
		{
			output.push_back(static_cast<char>(0xF0u | (codepoint >> 18)));
			output.push_back(static_cast<char>(0x80u | ((codepoint >> 12) & 0x3Fu)));
			output.push_back(static_cast<char>(0x80u | ((codepoint >> 6) & 0x3Fu)));
			output.push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
		}
	}

	namespace
	{
		constexpr Color hueStops[] = {
			{ 1, 0, 0 }, { 1, 1, 0 }, { 0, 1, 0 }, { 0, 1, 1 },
			{ 0, 0, 1 }, { 1, 0, 1 }, { 1, 0, 0 }
		};

		struct PickerState
		{
			float hue = 0;
			float saturation = 0;
			float brightness = 0;
			Color previous;
			Color beforeEdit;
			std::string hex;

			void sync(Color color)
			{
				if (color.r == previous.r && color.g == previous.g && color.b == previous.b)
					return;
				previous = color;
				brightness = std::max({ color.r, color.g, color.b });
				const float delta = brightness - std::min({ color.r, color.g, color.b });
				if (brightness > 0)
					saturation = delta / brightness;
				if (delta <= 0)
					return;
				if (brightness == color.r)
					hue = (color.g - color.b) / delta;
				else if (brightness == color.g)
					hue = 2 + (color.b - color.r) / delta;
				else
					hue = 4 + (color.r - color.g) / delta;
				if (hue < 0)
					hue += 6;
			}

			Color tint() const
			{
				const int i = std::clamp(static_cast<int>(hue), 0, 5);
				const Color a = hueStops[i];
				const Color b = hueStops[i + 1];
				return { std::lerp(a.r, b.r, hue - i), std::lerp(a.g, b.g, hue - i), std::lerp(a.b, b.b, hue - i) };
			}

			void update(Color& color)
			{
				const Color pure = tint();
				color.r = brightness * std::lerp(1.0f, pure.r, saturation);
				color.g = brightness * std::lerp(1.0f, pure.g, saturation);
				color.b = brightness * std::lerp(1.0f, pure.b, saturation);
				previous = color;
			}

			void format(Color color)
			{
				constexpr char digits[] = "0123456789ABCDEF";
				const auto packed = color.packed();
				hex.resize(7);
				hex[0] = '#';
				for (int i = 0; i < 3; ++i)
				{
					const auto channel = (packed >> (8 * i)) & 255;
					hex[1 + 2 * i] = digits[channel >> 4];
					hex[2 + 2 * i] = digits[channel & 15];
				}
			}
		};

		void drawScrollIndicator(Context& context, const Rect& contentRect, float contentHeight,
			float scrollY, float maxScroll, const Theme& theme)
		{
			if (maxScroll <= 0.0f || contentHeight <= 0.0f)
				return;

			const float barWidth = 4.0f;
			const float viewHeight = contentRect.height;
			const float barHeight = std::max(barWidth, viewHeight * viewHeight / contentHeight);
			const float barX = contentRect.right() + (theme.spacing.windowPadding.x - barWidth) * 0.5f;
			const float track = std::max(0.0f, viewHeight - barHeight);
			const float barY = contentRect.y + track * (scrollY / maxScroll);
			context.fillRect({ barX, barY, barWidth, barHeight }, theme.colors.accent);
		}
	}

	struct Context::Typeface
	{
		Font font;
		Texture texture{};
		float top = 0;
		float bottom = 0;
	};

	struct Context::Impl
	{
		DrawData data;
		Vec2 displaySize;
		float scale = 1.0f;
		std::uintptr_t atlasTextureId = 0;
		Vec2 whiteUv{ 0.5f, 0.5f };
		Rect cornerUv{};
		Rect shadowUv{};
		Rect glowUv{};
		enum class LayoutDirection : std::uint8_t
		{
			vertical,
			horizontal
		};

		struct LayoutState
		{
			LayoutDirection direction = LayoutDirection::vertical;
			Vec2 origin;
			Vec2 extent;
			Vec2 padding;
			Rect contentRegion;
			Vec2 previousItemPosition;
			Vec2 previousItemSize;
			float lineTop = 0.0f;
			float lineHeight = 0.0f;
			bool paddingLayout = false;
			bool windowLayout = false;
			bool childLayout = false;
			bool groupLayout = false;
			bool columnLayout = false;
			bool hasItem = false;
		};

		static constexpr std::size_t kLayerCount = 5;

		struct LayerState
		{
			std::vector<DrawCommand> commands;
		};

		struct SavedState
		{
			Vec2 cursorPosition;
			Rect contentRegion;
			Vec2 padding;
			std::size_t layoutStackSize = 0;
			std::size_t containerStackSize = 0;
			std::size_t alignmentStackSize = 0;
			std::size_t idStackSize = 0;
			std::size_t clipStackSize = 0;
			std::size_t zStackSize = 0;
			std::size_t layerStackSize = 0;
		};

		struct SectionState
		{
			SavedState saved;
			Rect card;
			float paddingY;
			std::size_t command;
		};

		struct SettingRow
		{
			SavedState saved;
			Vec2 size;
		};

		std::vector<SettingRow> settingRows;
		std::vector<SectionState> sections;

		struct PopupState
		{
			Id id = 0;
			Vec2 openPosition;
			Rect rect;
			bool submitted = false;
			int firstItem = 0;
			int highlighted = 0;
			Vec2 lastPointer;
			Color originalColor;
			bool recording = false;
			float progress = 0;
		};

		struct PopupFrame
		{
			SavedState saved;
			Id id = 0;
			std::uint32_t opacity = 256;
		};

		enum class SurfaceKind : std::uint8_t
		{
			root,
			window,
			popup
		};

		struct Surface
		{
			SurfaceKind kind = SurfaceKind::root;
			Id id = 0;

			bool operator==(const Surface& other) const noexcept
			{
				return kind == other.kind && id == other.id;
			}
		};

		enum class ContainerKind : std::uint8_t
		{
			window,
			child,
			columns
		};

		struct ColumnsState
		{
			int count = 0;
			int index = 0;
			float gap = 0.0f;
			float width = 0.0f;
			float tallest = 0.0f;
			Vec2 origin;
		};

		struct ContainerState
		{
			ContainerKind kind = ContainerKind::window;
			SavedState saved;
			Rect rect;
			Rect contentRect;
			Id scrollId = 0;
			float scrollY = 0.0f;
			bool hovered = false;
			ColumnsState columns;
		};

		LayoutState makeLayout(LayoutDirection direction, Vec2 origin, Vec2 padding = {},
			Rect contentRegion = {}, bool paddingLayout = false, bool windowLayout = false,
			bool childLayout = false, bool groupLayout = false, bool columnLayout = false) const noexcept
		{
			LayoutState layout;
			layout.direction = direction;
			layout.origin = origin;
			layout.padding = padding;
			layout.contentRegion = contentRegion;
			layout.lineTop = origin.y;
			layout.paddingLayout = paddingLayout;
			layout.windowLayout = windowLayout;
			layout.childLayout = childLayout;
			layout.groupLayout = groupLayout;
			layout.columnLayout = columnLayout;
			return layout;
		}

		void alignCursorX(float itemWidth) noexcept
		{
			if (layoutStack.empty() || layoutStack.back().direction != LayoutDirection::vertical)
				return;
			if (alignmentStack.empty())
				return;

			const Align align = alignmentStack.back();
			const float startX = std::max(cursorPosition.x, contentRegion.x);
			const float available = std::max(0.0f, contentRegion.right() - startX);
			const float remaining = std::max(0.0f, available - itemWidth);
			const float offset = align == Align::center
				? remaining * 0.5f
				: align == Align::right ? remaining : 0.0f;
			cursorPosition.x = startX + offset;
		}

		SavedState saveState() const noexcept
		{
			return {
				cursorPosition,
				contentRegion,
				padding,
				layoutStack.size(),
				containerStack.size(),
				alignmentStack.size(),
				idStack.size(),
				currentClipStack().size(),
				currentZStack().size(),
				layerStack.size()
			};
		}

		void restoreState(const SavedState& state) noexcept
		{
			layerStack.resize(state.layerStackSize);
			containerStack.resize(state.containerStackSize);
			alignmentStack.resize(state.alignmentStackSize);
			layoutStack.resize(state.layoutStackSize);
			idStack.resize(state.idStackSize);
			currentClipStack().resize(state.clipStackSize);
			currentZStack().resize(state.zStackSize);
			cursorPosition = state.cursorPosition;
			contentRegion = state.contentRegion;
			padding = state.padding;
		}

		Typeface body;
		Typeface heading;
		Typeface caption;
		const Typeface* activeFont = &body;
		std::vector<FontRole> fontStack;

		Typeface& slot(FontRole role) noexcept
		{
			if (role == FontRole::heading)
				return heading;
			if (role == FontRole::caption)
				return caption;
			return body;
		}

		const Typeface& face(FontRole role) noexcept
		{
			const auto& selected = slot(role);
			return selected.font.glyphs.empty() ? body : selected;
		}

		void refreshFont() noexcept
		{
			activeFont = fontStack.empty() ? &body : &face(fontStack.back());
		}

		const Typeface& widgetFont(FontRole role) noexcept
		{
			return fontStack.empty() ? face(role) : *activeFont;
		}

		Font iconFont;
		Texture iconTexture{};
		template<typename T>
		struct Override
		{
			T* target;
			T saved;

			void swap() noexcept
			{
				std::swap(*target, saved);
			}
		};

		struct StyleOverride
		{
			std::variant<Override<float>, Override<Vec2>> entry;

			void swap() noexcept
			{
				std::visit([](auto& value) { value.swap(); }, entry);
			}
		};

		Theme theme;
		std::vector<Override<Color>> colorStack;
		std::vector<StyleOverride> styleStack;

		template<typename T, typename Group, typename Stack>
		static void pushOverride(Stack& stack, Group& group, T Group::* field, T value)
		{
			if (!field)
				return;
			T& target = group.*field;
			stack.push_back({ Override<T>{ &target, target } });
			target = value;
		}

		template<typename Stack>
		static void popOverrides(Stack& stack, std::size_t count) noexcept
		{
			while (count && !stack.empty())
			{
				stack.back().swap();
				stack.pop_back();
				--count;
			}
		}

		Vec2 cursorPosition;
		Rect contentRegion;
		Vec2 padding;
		std::vector<LayoutState> layoutStack;
		std::vector<ContainerState> containerStack;
		std::vector<Align> alignmentStack;
		std::unordered_map<Id, float, IdHash> scrollOffsets;
		struct WindowState
		{
			Id id;
			Rect rect;
			std::uint64_t lastFrame;
		};

		std::vector<WindowState> windows;
		std::unordered_map<Id, std::size_t, IdHash> windowIndices;
		Id focusedWindow = 0;
		Id pressedWindow = 0;
		std::uint64_t frameIndex = 0;
		struct AnimationEntry
		{
			AnimationState state;
			std::uint64_t lastFrame;
		};

		std::pmr::unsynchronized_pool_resource animationPool{ std::pmr::pool_options{ 0, 128 } };
		std::pmr::unordered_map<Id, AnimationEntry, IdHash> animations{ &animationPool };
		std::size_t animationsSeen = 0;
		std::uint64_t lastInteractionFrame = 0;
		Vec2 windowDragOffset;
		Vec2 windowResizeOffset;
		bool wheelConsumed = false;
		Vec2 mousePosition;
		std::uint8_t mouseButtons = 0;
		std::uint8_t mouseButtonsPressed = 0;
		std::uint8_t mouseButtonsReleased = 0;
		std::uint8_t pendingMouseButtonsPressed = 0;
		std::uint8_t pendingMouseButtonsReleased = 0;
		float mouseWheelDelta = 0.0f;
		std::array<std::uint8_t, kKeyStateCount> keysDown{};
		std::array<std::uint8_t, kKeyStateCount> keysPressed{};
		std::array<std::uint8_t, kKeyStateCount> keysReleased{};
		std::array<std::uint8_t, kKeyStateCount> pendingKeysPressed{};
		std::array<std::uint8_t, kKeyStateCount> pendingKeysReleased{};
		std::array<float, kKeyStateCount> keyDownDurations{};
		std::chrono::steady_clock::time_point lastFrameTime{};
		bool hasFrameTime = false;
		std::string textInput;
		std::string pendingTextInput;
		Cursor cursorShape = Cursor::arrow;
		bool wantCaptureMouse = false;
		bool wantCaptureKeyboard = false;
		Id hoveredId = 0;
		Id activeId = 0;
		int pressedNavigationItem = -1;
		Id focusedId = 0;
		struct TextEdit
		{
			Id owner = 0;
			std::size_t caret = 0;
			std::size_t anchor = 0;
			std::size_t first = 0;
			bool seen = false;
			std::chrono::steady_clock::time_point blink;
		} edit;
		std::unordered_map<Id, PickerState, IdHash> pickers;
		std::string numberBuffer;
		std::string numberPreview;
		double originalNumber = 0;
		std::function<std::string()> readClipboard;
		std::function<bool(std::string_view)> writeClipboard;
		float frameDelta = 0;
		float motionDelta() const noexcept
		{
			return theme.motion.enabled && theme.motion.speed > 0 ? frameDelta * theme.motion.speed : 0;
		}
		struct Blend
		{
			float halfLife;
			float factor;
		};
		std::array<Blend, 4> blends{};
		std::size_t blendCount = 0;

		float blendFactor(float halfLife) noexcept
		{
			if (!theme.motion.enabled || !(theme.motion.speed > 0) || !(halfLife > 0.0f))
				return 1.0f;
			halfLife /= theme.motion.speed;
			for (std::size_t i = 0; i < blendCount; ++i)
				if (blends[i].halfLife == halfLife)
					return blends[i].factor;

			const float factor = -std::expm1(-std::numbers::ln2_v<float> * frameDelta / halfLife);
			if (blendCount < blends.size())
				blends[blendCount++] = { halfLife, factor };
			return factor;
		}

		bool activeIdSeen = false;
		std::vector<Id> idStack;
		std::array<LayerState, kLayerCount> layers;
		std::vector<Layer> layerStack;
		std::vector<std::vector<Rect>> clipStacks = std::vector<std::vector<Rect>>(1);
		std::vector<std::vector<int>> zStacks = std::vector<std::vector<int>>(1);
		std::vector<DrawCommand> commandScratch;
		bool drawListActive = false;
		Layer drawListLayer = Layer::background;
		std::vector<PopupState> popups;
		std::vector<PopupFrame> popupFrames;
		std::vector<SavedState> overlayFrames;
		Surface topSurface;

		Id currentId() const noexcept
		{
			return idStack.empty() ? kIdSeed : idStack.back();
		}

		Layer activeLayer() const noexcept
		{
			return layerStack.empty() ? Layer::window : layerStack.back();
		}

		std::vector<Rect>& currentClipStack() noexcept
		{
			return clipStacks[layerStack.size()];
		}

		const std::vector<Rect>& currentClipStack() const noexcept
		{
			return clipStacks[layerStack.size()];
		}

		std::vector<int>& currentZStack() noexcept
		{
			return zStacks[layerStack.size()];
		}

		const std::vector<int>& currentZStack() const noexcept
		{
			return zStacks[layerStack.size()];
		}

		int currentZ() const noexcept
		{
			const std::vector<int>& stack = currentZStack();
			return stack.empty() ? 0 : stack.back();
		}

		Rect currentClip() const
		{
			const std::vector<Rect>& stack = currentClipStack();
			if (!stack.empty())
				return stack.back();
			return { 0.0f, 0.0f, displaySize.x, displaySize.y };
		}

		float scrollYFor(Id id) const noexcept
		{
			const auto it = scrollOffsets.find(id);
			return it != scrollOffsets.end() ? it->second : 0.0f;
		}

		float activeScrollY() const noexcept
		{
			if (containerStack.empty())
				return 0.0f;
			return containerStack.back().scrollY;
		}

		void bringToFront(Id id)
		{
			const auto first = windowIndices.at(id);
			if (first + 1 == windows.size())
				return;
			std::rotate(windows.begin() + first, windows.begin() + first + 1, windows.end());
			for (std::size_t i = first; i < windows.size(); ++i)
				windowIndices.at(windows[i].id) = i;
		}

		Vec2 toPixels(Vec2 value) const noexcept
		{
			return { value.x * scale, value.y * scale };
		}

		Rect toPixels(Rect rect) const noexcept
		{
			return { rect.x * scale, rect.y * scale, rect.width * scale, rect.height * scale };
		}

		std::string tooltipBody;

		Rect lastItem() const noexcept
		{
			if (layoutStack.empty() || !layoutStack.back().hasItem)
				return {};
			const auto& layout = layoutStack.back();
			return { layout.previousItemPosition.x, layout.previousItemPosition.y,
				layout.previousItemSize.x, layout.previousItemSize.y };
		}

		Surface currentSurface() const noexcept
		{
			if (!popupFrames.empty())
				return { SurfaceKind::popup, popupFrames.back().id };
			for (auto it = containerStack.rbegin(); it != containerStack.rend(); ++it)
			{
				if (it->kind == ContainerKind::window)
					return { SurfaceKind::window, it->scrollId };
			}
			return {};
		}

		Surface surfaceAt(Vec2 point) const noexcept
		{
			for (auto it = popups.rbegin(); it != popups.rend(); ++it)
			{
				if (it->rect.contains(point))
					return { SurfaceKind::popup, it->id };
			}
			for (auto it = windows.rbegin(); it != windows.rend(); ++it)
			{
				if (it->lastFrame == frameIndex && it->rect.contains(point))
					return { SurfaceKind::window, it->id };
			}
			return {};
		}

		bool hitTestSurface(Rect rect, Surface surface) const noexcept
		{
			if (!overlayFrames.empty())
				return false;
			const Layer layer = activeLayer();
			if (layer == Layer::overlay || layer == Layer::foreground)
				return false;
			if (!(surface == topSurface))
				return false;
			const Rect clip = currentClip();
			if (clip.width <= 0.0f || clip.height <= 0.0f)
				return false;
			const Vec2 mouse = toPixels(mousePosition);
			return toPixels(rect).contains(mouse) && clip.contains(mouse);
		}

		Rect drawClip() const noexcept
		{
			return drawListActive ? Rect{ 0.0f, 0.0f, displaySize.x, displaySize.y } : currentClip();
		}

		static bool visible(Rect bounds, Rect clip, float margin = 2.0f) noexcept
		{
			return bounds.right() + margin > clip.x && bounds.x - margin < clip.right() &&
				bounds.bottom() + margin > clip.y && bounds.y - margin < clip.bottom();
		}

		bool textVisible(const Typeface& face, float y, float height) const noexcept
		{
			const Rect clip = drawClip();
			if (clip.width <= 0 || clip.height <= 0)
				return false;
			if (height != face.font.lineHeight)
				return true;
			const float baseline = (y + face.font.ascent) * scale;
			return baseline + face.top * scale < clip.bottom() + 2 &&
				baseline + face.bottom * scale > clip.y - 2;
		}

		void fadePopup(std::size_t firstVertex) noexcept
		{
			if (popupFrames.empty() || popupFrames.back().opacity == 256)
				return;
			const auto opacity = popupFrames.back().opacity;
			for (std::size_t i = firstVertex; i < data.vertices.size(); ++i)
			{
				auto& color = data.vertices[i].color;
				const auto alpha = ((color >> 24) * opacity + 128) >> 8;
				color = (color & 0x00FFFFFFu) | (alpha << 24);
			}
		}

		template <typename Emit>
		void submit(Emit&& emit, std::uintptr_t textureId, Rect clip)
		{
			const Layer targetLayer = drawListActive ? drawListLayer : activeLayer();
			if (clip.width <= 0.0f || clip.height <= 0.0f)
				return;

			LayerState& layer = layers[static_cast<std::size_t>(targetLayer)];
			const auto before = data.indices.size();
			const auto firstVertex = data.vertices.size();
			emit(data);
			if (targetLayer == Layer::popup)
				fadePopup(firstVertex);
			const auto count = static_cast<std::uint32_t>(data.indices.size() - before);
			if (count != 0)
				detail::addCommand(layer.commands, static_cast<std::uint32_t>(before), clip, count,
					textureId, drawListActive ? 0 : currentZ());
		}

		template <typename Emit>
		void submit(Emit&& emit, std::uintptr_t textureId)
		{
			submit(emit, textureId, drawClip());
		}

		template <typename Emit>
		void submitShape(Emit&& emit)
		{
			submit(emit, atlasTextureId);
		}
	};

	Context::Context()
		: impl(std::make_unique<Impl>())
	{
	}

	Context::~Context() = default;

	void Context::newFrame()
	{
		newFrame(-1.0f);
	}

	void Context::newFrame(float deltaSeconds)
	{
		popColor(impl->colorStack.size());
		popStyle(impl->styleStack.size());
		impl->fontStack.clear();
		impl->activeFont = &impl->body;
		const auto now = std::chrono::steady_clock::now();
		float delta = deltaSeconds;
		if (!std::isfinite(delta) || delta < 0)
			delta = impl->hasFrameTime ? std::chrono::duration<float>(now - impl->lastFrameTime).count() : 0.0f;
		impl->frameDelta = delta;
		impl->blendCount = 0;
		if (impl->edit.owner && impl->edit.owner == impl->focusedId && !impl->edit.seen)
			impl->focusedId = 0;
		impl->edit.seen = false;
		impl->lastFrameTime = now;
		impl->hasFrameTime = true;
		for (std::size_t i = 0; i < kKeyStateCount; ++i)
		{
			if (impl->keysDown[i] != 0)
				impl->keyDownDurations[i] += delta;
			else
				impl->keyDownDurations[i] = 0.0f;
		}

		if (impl->activeId != 0 && !impl->activeIdSeen)
			impl->activeId = 0;
		impl->activeIdSeen = false;
		impl->wantCaptureMouse = false;
		impl->wantCaptureKeyboard = false;
		impl->hoveredId = 0;
		impl->mouseButtonsPressed = impl->pendingMouseButtonsPressed;
		impl->mouseButtonsReleased = impl->pendingMouseButtonsReleased;
		impl->pendingMouseButtonsPressed = 0;
		impl->pendingMouseButtonsReleased = 0;
		impl->pressedWindow = 0;
		std::size_t keptPopups = 0;
		while (keptPopups < impl->popups.size() && impl->popups[keptPopups].submitted)
			++keptPopups;
		if (keptPopups < impl->popups.size())
			impl->popups.resize(keptPopups);
		for (Impl::PopupState& popup : impl->popups)
			popup.submitted = false;
		impl->topSurface = impl->surfaceAt(impl->mousePosition);

		impl->keysPressed = impl->pendingKeysPressed;
		impl->keysReleased = impl->pendingKeysReleased;
		impl->pendingKeysPressed.fill(0);
		impl->pendingKeysReleased.fill(0);

		const bool hadPopups = !impl->popups.empty();
		const std::uint8_t popupButtonMask =
			mouseButtonMask(MouseButton::left) | mouseButtonMask(MouseButton::right);
		const bool popupPress = hadPopups && (impl->mouseButtonsPressed & popupButtonMask) != 0;
		bool popupPressConsumed = false;
		if (popupPress)
		{
			int containing = -1;
			for (std::size_t i = 0; i < impl->popups.size(); ++i)
			{
				if (impl->popups[i].rect.contains(impl->mousePosition))
					containing = static_cast<int>(i);
			}
			const int top = static_cast<int>(impl->popups.size()) - 1;
			if (containing < top)
			{
				if (containing < 0)
					impl->popups.clear();
				else
					impl->popups.resize(static_cast<std::size_t>(containing + 1));
				popupPressConsumed = true;
			}
		}
		if (popupPressConsumed)
			impl->mouseButtonsPressed = static_cast<std::uint8_t>(impl->mouseButtonsPressed & ~popupButtonMask);
		if (impl->keysPressed[static_cast<std::size_t>(Key::escape)] && !impl->popups.empty())
		{
			if (impl->popups.back().recording)
				impl->popups.back().recording = false;
			else
				impl->popups.pop_back();
		}

		if (!hadPopups && (impl->mouseButtonsPressed & popupButtonMask) != 0)
		{
			const Id window = impl->topSurface.kind == Impl::SurfaceKind::window
				? impl->topSurface.id
				: 0;
			impl->pressedWindow = window;
			if (window == 0)
			{
				impl->focusedWindow = 0;
			}
			else
			{
				impl->focusedWindow = window;
				impl->bringToFront(window);
			}
		}
		++impl->frameIndex;
		if (impl->frameIndex % 64 == 0 && impl->animationsSeen < impl->animations.size())
		{
			std::erase_if(impl->animations, [frame = impl->frameIndex](const auto& entry)
			{
				return frame - entry.second.lastFrame > kAnimationRetention;
			});
		}
		impl->animationsSeen = 0;
		impl->textInput.swap(impl->pendingTextInput);
		impl->pendingTextInput.clear();
		impl->cursorShape = Cursor::arrow;
		impl->cursorPosition = {};
		impl->contentRegion = {
			0.0f,
			0.0f,
			impl->displaySize.x / impl->scale,
			impl->displaySize.y / impl->scale
		};
		impl->padding = {};
		impl->wheelConsumed = false;
		impl->containerStack.clear();
		impl->sections.clear();
		impl->settingRows.clear();
		impl->alignmentStack.clear();
		impl->layoutStack.clear();
		impl->layoutStack.push_back(impl->makeLayout(
			Impl::LayoutDirection::vertical,
			{ impl->contentRegion.x, impl->contentRegion.y },
			{},
			impl->contentRegion,
			false));
		impl->idStack.clear();
		impl->layerStack.clear();
		if (impl->clipStacks.empty())
			impl->clipStacks.resize(1);
		for (auto& stack : impl->clipStacks)
			stack.clear();
		if (impl->zStacks.empty())
			impl->zStacks.resize(1);
		for (auto& stack : impl->zStacks)
			stack.clear();
		for (auto& layer : impl->layers)
		{
			layer.commands.clear();
		}
		impl->data.displaySize = impl->displaySize;
		impl->data.vertices.clear();
		impl->data.indices.clear();
		impl->data.commands.clear();
		impl->data.backdrops.clear();
	}

	void Context::render()
	{
		auto& commands = impl->data.commands;
		commands.clear();
		for (auto& layer : impl->layers)
		{
			if (!commandsSortedByZ(layer.commands))
				stableSortCommandsByZ(layer.commands, impl->commandScratch);
			commands.insert(commands.end(), layer.commands.begin(), layer.commands.end());
		}
	}

	void Context::backdropBlur(Rect rect, float sigma, float rounding)
	{
		if (sigma > 0)
			glass(rect, {}, rounding, { sigma, 0, 0, 0 });
	}

	void Context::glass(Rect rect, Color tint, float rounding, GlassStyle style)
	{
		if (rect.width <= 0 || rect.height <= 0 || tint.a <= 0)
			return;
		const Rect bounds = impl->toPixels(rect);
		const Rect clip = impl->currentClip();
		if (clip.width <= 0 || clip.height <= 0 || !Impl::visible(bounds, clip))
			return;
		const float radius = std::clamp(rounding * impl->scale, 0.0f, std::min(bounds.width, bounds.height) * 0.5f);
		style.blur = std::clamp(style.blur * impl->scale, 0.0f, 8.0f);
		style.refraction = std::clamp(style.refraction * impl->scale, 0.0f, 32.0f);
		style.opacity = std::clamp(style.opacity, 0.0f, 1.0f);
		style.highlight = std::clamp(style.highlight, 0.0f, 1.0f);
		auto& data = impl->data;
		const auto first = data.vertices.size();
		const auto offset = static_cast<Index>(data.indices.size());
		if (radius > 0)
			detail::addRoundedRectFill(data, bounds, radius, tint.packed(), impl->whiteUv);
		else
			detail::addQuad(data, snapRect(bounds), tint.packed(), impl->whiteUv);
		const auto layer = impl->activeLayer();
		if (layer == Layer::popup)
			impl->fadePopup(first);
		if (style.opacity == 1 && style.highlight == 0)
		{
			detail::addCommand(impl->layers[static_cast<std::size_t>(layer)].commands, offset, clip,
				static_cast<Index>(data.indices.size() - offset), impl->atlasTextureId, impl->currentZ());
			return;
		}
		data.backdrops.push_back({ bounds, radius, style });
		if (style.highlight > 0 && impl->theme.motion.enabled && impl->theme.motion.speed > 0)
		{
			const Vec2 mouse = mousePosition();
			if (mouse.x >= 0 && mouse.y >= 0)
			{
				const float dx = mouse.x - rect.x - rect.width * 0.5f;
				const float dy = mouse.y - rect.y - rect.height * 0.5f;
				const float influence = 110.0f / (6400.0f + dx * dx + dy * dy);
				const float x = -0.5f + dx * influence;
				const float y = -0.866f + dy * influence;
				const float inv = 1.0f / std::sqrt(x * x + y * y);
				data.backdrops.back().light = { x * inv, y * inv };
			}
		}
		impl->layers[static_cast<std::size_t>(layer)].commands.push_back({ offset,
			static_cast<Index>(data.indices.size() - offset), clip, impl->atlasTextureId, impl->currentZ(),
			static_cast<std::uint32_t>(data.backdrops.size()) });
	}

	void Context::shadow(Rect rect, Color color, float radius, Vec2 offset)
	{
		if (!impl->theme.shadows.enabled || impl->shadowUv.width <= 0 || impl->shadowUv.height <= 0 ||
			radius <= 0 || color.a <= 0 || rect.width <= 0 || rect.height <= 0)
			return;
		const Rect bounds = impl->toPixels(rect);
		const Vec2 shift = impl->toPixels(offset);
		const float extent = radius * impl->scale;
		if (!Impl::visible({ bounds.x + shift.x, bounds.y + shift.y, bounds.width, bounds.height },
			impl->drawClip(), extent))
			return;
		impl->submitShape([&](DrawData& data)
		{
			detail::addShadow(data, bounds, impl->shadowUv, color.packed(), extent, shift);
		});
	}

	void Context::glow(Rect rect, Color color, float radius)
	{
		if (!impl->theme.glow.enabled || impl->glowUv.width <= 0 || radius <= 0 ||
			color.a <= 0 || rect.width <= 0 || rect.height <= 0)
			return;
		const Rect bounds = impl->toPixels(rect);
		const float extent = radius * impl->scale;
		if (!Impl::visible(bounds, impl->drawClip(), extent))
			return;
		impl->submitShape([&](DrawData& data)
		{
			detail::addGlow(data, bounds, impl->glowUv, color.packed(), extent);
		});
	}

	void Context::accentGlow(Rect rect, float strength)
	{
		const auto& theme = impl->theme;
		Color tint = theme.colors.accent;
		tint.a *= theme.glow.intensity * strength;
		if (tint.a >= 0.5f / 255.0f)
			glow(rect, tint, theme.glow.radius);
	}

	void Context::fillRect(Rect rect, Color color, float rounding)
	{
		if (rect.width <= 0.0f || rect.height <= 0.0f)
			return;

		const Rect scaledRect = impl->toPixels(rect);
		const Rect clip = impl->drawClip();
		if (!Impl::visible(scaledRect, clip))
			return;
		const float scaledRounding = rounding * impl->scale;
		impl->submit([&](DrawData& data)
		{
			const bool aligned = pixelAligned(scaledRect);
			const auto packed = packColor(color);
			if (scaledRounding <= 0.0f)
				detail::addQuad(data, aligned ? scaledRect : snapRect(scaledRect), packed, impl->whiteUv);
			else if (aligned && impl->cornerUv.width > 0 && scaledRounding <= detail::maxBakedRadius
				&& scaledRounding == static_cast<int>(scaledRounding)
				&& std::min(scaledRect.width, scaledRect.height) >= scaledRounding * 2 + 1)
				detail::addCornerGrid(data, scaledRect, impl->cornerUv, packed, static_cast<int>(scaledRounding));
			else
				detail::addRoundedRectFill(data, scaledRect, scaledRounding, packed, impl->whiteUv);
		}, impl->atlasTextureId, clip);
	}

	void Context::fillRect(Rect rect, const Gradient& gradient, float rounding)
	{
		if (rect.width <= 0.0f || rect.height <= 0.0f)
			return;

		const Rect scaledRect = impl->toPixels(rect);
		if (!Impl::visible(scaledRect, impl->drawClip()))
			return;
		const float scaledRounding = rounding * impl->scale;
		impl->submitShape([&](DrawData& data)
		{
			if (scaledRounding <= 0.0f)
				detail::addQuad(data, snapRect(scaledRect), gradient, impl->whiteUv);
			else
				detail::addRoundedRectFill(data, scaledRect, scaledRounding, gradient, impl->whiteUv);
		});
	}

	void Context::strokeRect(Rect rect, Color color, float thickness, float rounding)
	{
		if (rect.width <= 0.0f || rect.height <= 0.0f || thickness <= 0.0f)
			return;

		if (thickness * 2.0f >= rect.width || thickness * 2.0f >= rect.height)
		{
			fillRect(rect, color, rounding);
			return;
		}

		const Rect scaledRect = impl->toPixels(rect);
		if (!Impl::visible(scaledRect, impl->drawClip()))
			return;
		const float scaledThickness = thickness * impl->scale;
		const float scaledRounding = rounding * impl->scale;
		const std::uint32_t packedColor = color.packed();
		impl->submitShape([&](DrawData& data)
		{
			if (scaledRounding <= 0.0f)
			{
				const Rect target = snapRect(scaledRect);
				const float edge = snapThickness(scaledThickness);
				const float innerHeight = std::max(0.0f, target.height - edge * 2.0f);
				detail::addQuad(data, { target.x, target.y, target.width, edge }, packedColor, impl->whiteUv);
				detail::addQuad(data, { target.x, target.bottom() - edge, target.width, edge }, packedColor, impl->whiteUv);
				detail::addQuad(data, { target.x, target.y + edge, edge, innerHeight }, packedColor, impl->whiteUv);
				detail::addQuad(data, { target.right() - edge, target.y + edge, edge, innerHeight }, packedColor, impl->whiteUv);
			}
			else
			{
				detail::addRoundedRectStroke(data, scaledRect, scaledRounding, scaledThickness, packedColor, impl->whiteUv);
			}
		});
	}

	void Context::strokeRect(Rect rect, const Gradient& gradient, float thickness, float rounding)
	{
		if (rect.width <= 0.0f || rect.height <= 0.0f || thickness <= 0.0f)
			return;

		if (thickness * 2.0f >= rect.width || thickness * 2.0f >= rect.height)
		{
			fillRect(rect, gradient, rounding);
			return;
		}

		const Rect scaledRect = impl->toPixels(rect);
		if (!Impl::visible(scaledRect, impl->drawClip()))
			return;
		const float scaledThickness = thickness * impl->scale;
		const float scaledRounding = rounding * impl->scale;
		impl->submitShape([&](DrawData& data)
		{
			if (scaledRounding <= 0.0f)
			{
				const Rect target = snapRect(scaledRect);
				const float edge = snapThickness(scaledThickness);
				const float innerHeight = std::max(0.0f, target.height - edge * 2.0f);
				detail::addGradientQuad(data, target, gradient, { target.x, target.y, target.width, edge }, impl->whiteUv);
				detail::addGradientQuad(data, target, gradient, { target.x, target.bottom() - edge, target.width, edge }, impl->whiteUv);
				detail::addGradientQuad(data, target, gradient, { target.x, target.y + edge, edge, innerHeight }, impl->whiteUv);
				detail::addGradientQuad(data, target, gradient, { target.right() - edge, target.y + edge, edge, innerHeight }, impl->whiteUv);
			}
			else
			{
				detail::addRoundedRectStroke(data, scaledRect, scaledRounding, scaledThickness, gradient, impl->whiteUv);
			}
		});
	}

	void Context::line(Vec2 from, Vec2 to, Color color, float thickness)
	{
		line(from, to, color, color, thickness);
	}

	void Context::line(Vec2 from, Vec2 to, Color fromColor, Color toColor, float thickness)
	{
		if (thickness <= 0.0f)
			return;

		const float scaledThickness = snapThickness(thickness * impl->scale);
		const Vec2 scaledFrom = snapLinePoint(impl->toPixels(from), scaledThickness);
		const Vec2 scaledTo = snapLinePoint(impl->toPixels(to), scaledThickness);
		const Rect bounds{ std::min(scaledFrom.x, scaledTo.x), std::min(scaledFrom.y, scaledTo.y),
			std::abs(scaledFrom.x - scaledTo.x), std::abs(scaledFrom.y - scaledTo.y) };
		if (!Impl::visible(bounds, impl->drawClip(), scaledThickness * 0.5f + 2.0f))
			return;
		impl->submitShape([&](DrawData& data)
		{
			detail::addSegment(data, scaledFrom, scaledTo, fromColor.packed(), toColor.packed(),
				scaledThickness * 0.5f, impl->whiteUv);
		});
	}

	void Context::fillCircle(Vec2 center, float radius, Color color)
	{
		fillCircle(center, radius, color, color);
	}

	void Context::fillCircle(Vec2 center, float radius, Color innerColor, Color outerColor)
	{
		if (radius <= 0.0f)
			return;

		const Vec2 scaledCenter = impl->toPixels(center);
		const float scaledRadius = radius * impl->scale;
		if (!Impl::visible({ scaledCenter.x, scaledCenter.y, 0, 0 }, impl->drawClip(),
			scaledRadius + 2.0f))
			return;
		impl->submitShape([&](DrawData& data)
		{
			detail::addFillCircle(data, scaledCenter, scaledRadius, innerColor.packed(),
				outerColor.packed(), impl->whiteUv);
		});
	}

	void Context::strokeCircle(Vec2 center, float radius, Color color, float thickness)
	{
		strokeCircle(center, radius, color, color, thickness);
	}

	void Context::strokeCircle(Vec2 center, float radius, Color innerColor, Color outerColor, float thickness)
	{
		if (radius <= 0.0f || thickness <= 0.0f)
			return;

		const float halfThickness = thickness * 0.5f;
		if (halfThickness >= radius)
		{
			fillCircle(center, radius + halfThickness, innerColor, outerColor);
			return;
		}

		const Vec2 scaledCenter = impl->toPixels(center);
		const float scaledRadius = radius * impl->scale;
		const float scaledThickness = thickness * impl->scale;
		if (!Impl::visible({ scaledCenter.x, scaledCenter.y, 0, 0 }, impl->drawClip(),
			scaledRadius + scaledThickness * 0.5f + 2.0f))
			return;
		impl->submitShape([&](DrawData& data)
		{
			detail::addStrokeCircle(data, scaledCenter, scaledRadius, scaledThickness,
				innerColor.packed(), outerColor.packed(), impl->whiteUv);
		});
	}

	void Context::image(Rect rect, Texture texture, Color tint)
	{
		if (rect.width <= 0.0f || rect.height <= 0.0f || texture.id == 0)
			return;

		const Rect scaledRect = impl->toPixels(rect);
		if (!Impl::visible(scaledRect, impl->drawClip()))
			return;
		impl->submit([&](DrawData& data)
		{
			detail::addImage(data, scaledRect, tint.packed());
		}, texture.id);
	}

	void Context::setAtlas(Texture texture, Vec2 whiteUv, Rect shadowUv)
	{
		impl->glowUv = {};
		impl->cornerUv = {};
		impl->shadowUv = texture.id ? shadowUv : Rect{};
		if (texture.id == 0)
		{
			impl->atlasTextureId = 0;
			impl->whiteUv = { 0.5f, 0.5f };
			return;
		}

		impl->atlasTextureId = texture.id;
		impl->whiteUv = whiteUv;
	}

	void Context::setFontAtlas(const FontAtlas& atlas, Texture texture)
	{
		setAtlas(texture, atlas.whiteUv, atlas.shadowUv);
		if (texture.id)
		{
			impl->glowUv = atlas.glowUv;
			impl->cornerUv = atlas.cornerUv;
		}
	}

	void Context::setFont(const Font& font, Texture texture)
	{
		setFont(FontRole::body, font, texture);
	}

	void Context::setFont(FontRole role, const Font& font, Texture texture)
	{
		auto& slot = impl->slot(role);
		slot.font = font;
		slot.texture = texture;
		slot.top = slot.bottom = 0;
		for (const Glyph& glyph : font.glyphs)
		{
			slot.top = std::min(slot.top, glyph.offset.y);
			slot.bottom = std::max(slot.bottom, glyph.offset.y + glyph.size.y);
		}
		impl->refreshFont();
	}

	void Context::pushFont(FontRole role)
	{
		impl->fontStack.push_back(role);
		impl->activeFont = &impl->face(role);
	}

	void Context::popFont() noexcept
	{
		if (!impl->fontStack.empty())
		{
			impl->fontStack.pop_back();
			impl->refreshFont();
		}
	}

	float Context::lineHeight() const noexcept
	{
		return impl->activeFont->font.lineHeight;
	}

	float Context::frameHeight() const noexcept
	{
		return std::max(lineHeight(), lineHeight() + impl->theme.spacing.framePadding.y * 2);
	}

	void Context::setTheme(const Theme& theme)
	{
		for (auto it = impl->colorStack.rbegin(); it != impl->colorStack.rend(); ++it)
			it->swap();
		for (auto it = impl->styleStack.rbegin(); it != impl->styleStack.rend(); ++it)
			it->swap();
		impl->theme = theme;
		for (auto& entry : impl->styleStack)
			entry.swap();
		for (auto& entry : impl->colorStack)
			entry.swap();
	}

	const Theme& Context::theme() const noexcept
	{
		return impl->theme;
	}

	void Context::pushColor(Color Theme::Colors::* field, Color value)
	{
		Impl::pushOverride(impl->colorStack, impl->theme.colors, field, value);
	}

	void Context::popColor(std::size_t count) noexcept
	{
		Impl::popOverrides(impl->colorStack, count);
	}

	void Context::pushStyle(float Theme::Rounding::* field, float value)
	{
		Impl::pushOverride(impl->styleStack, impl->theme.rounding, field, value);
	}

	void Context::pushStyle(float Theme::Spacing::* field, float value)
	{
		Impl::pushOverride(impl->styleStack, impl->theme.spacing, field, value);
	}

	void Context::pushStyle(float Theme::Sizing::* field, float value)
	{
		Impl::pushOverride(impl->styleStack, impl->theme.sizing, field, value);
	}

	void Context::pushStyle(float Theme::Shadows::* field, float value)
	{
		Impl::pushOverride(impl->styleStack, impl->theme.shadows, field, value);
	}

	void Context::pushStyle(float Theme::Glow::* field, float value)
	{
		Impl::pushOverride(impl->styleStack, impl->theme.glow, field, value);
	}

	void Context::pushStyle(float GlassStyle::* field, float value)
	{
		Impl::pushOverride(impl->styleStack, impl->theme.glass, field, value);
	}

	void Context::pushStyle(Vec2 Theme::Spacing::* field, Vec2 value)
	{
		Impl::pushOverride(impl->styleStack, impl->theme.spacing, field, value);
	}

	void Context::popStyle(std::size_t count) noexcept
	{
		Impl::popOverrides(impl->styleStack, count);
	}

	DrawList::DrawList(Context& context, Layer layer) noexcept
		: context(&context), layer(layer)
	{
	}

	void DrawList::shadow(Rect rect, Color color, float radius, Vec2 offset)
	{
		if (!context)
			return;
		context->beginDrawList(layer);
		context->shadow(rect, color, radius, offset);
		context->endDrawList();
	}

	void DrawList::glow(Rect rect, Color color, float radius)
	{
		if (!context)
			return;
		context->beginDrawList(layer);
		context->glow(rect, color, radius);
		context->endDrawList();
	}

	void DrawList::fillRect(Rect rect, Color color, float rounding)
	{
		if (!context)
			return;
		context->beginDrawList(layer);
		context->fillRect(rect, color, rounding);
		context->endDrawList();
	}

	void DrawList::fillRect(Rect rect, const Gradient& gradient, float rounding)
	{
		if (!context)
			return;
		context->beginDrawList(layer);
		context->fillRect(rect, gradient, rounding);
		context->endDrawList();
	}

	void DrawList::strokeRect(Rect rect, Color color, float thickness, float rounding)
	{
		if (!context)
			return;
		context->beginDrawList(layer);
		context->strokeRect(rect, color, thickness, rounding);
		context->endDrawList();
	}

	void DrawList::strokeRect(Rect rect, const Gradient& gradient, float thickness, float rounding)
	{
		if (!context)
			return;
		context->beginDrawList(layer);
		context->strokeRect(rect, gradient, thickness, rounding);
		context->endDrawList();
	}

	void DrawList::line(Vec2 from, Vec2 to, Color color, float thickness)
	{
		if (!context)
			return;
		context->beginDrawList(layer);
		context->line(from, to, color, thickness);
		context->endDrawList();
	}

	void DrawList::line(Vec2 from, Vec2 to, Color fromColor, Color toColor, float thickness)
	{
		if (!context)
			return;
		context->beginDrawList(layer);
		context->line(from, to, fromColor, toColor, thickness);
		context->endDrawList();
	}

	void DrawList::fillCircle(Vec2 center, float radius, Color color)
	{
		if (!context)
			return;
		context->beginDrawList(layer);
		context->fillCircle(center, radius, color);
		context->endDrawList();
	}

	void DrawList::fillCircle(Vec2 center, float radius, Color innerColor, Color outerColor)
	{
		if (!context)
			return;
		context->beginDrawList(layer);
		context->fillCircle(center, radius, innerColor, outerColor);
		context->endDrawList();
	}

	void DrawList::strokeCircle(Vec2 center, float radius, Color color, float thickness)
	{
		if (!context)
			return;
		context->beginDrawList(layer);
		context->strokeCircle(center, radius, color, thickness);
		context->endDrawList();
	}

	void DrawList::strokeCircle(Vec2 center, float radius, Color innerColor, Color outerColor, float thickness)
	{
		if (!context)
			return;
		context->beginDrawList(layer);
		context->strokeCircle(center, radius, innerColor, outerColor, thickness);
		context->endDrawList();
	}

	void DrawList::image(Rect rect, Texture texture, Color tint)
	{
		if (!context)
			return;
		context->beginDrawList(layer);
		context->image(rect, texture, tint);
		context->endDrawList();
	}

	void DrawList::text(Vec2 position, std::string_view text, const Font& font, Texture texture, Color color)
	{
		if (!context)
			return;
		context->beginDrawList(layer);
		context->text(position, text, font, texture, color);
		context->endDrawList();
	}

	DrawList Context::backgroundDrawList() noexcept
	{
		return DrawList(*this, Layer::background);
	}

	DrawList Context::foregroundDrawList() noexcept
	{
		return DrawList(*this, Layer::foreground);
	}

	void Context::beginDrawList(Layer layer) noexcept
	{
		impl->drawListActive = true;
		impl->drawListLayer = layer;
	}

	void Context::endDrawList() noexcept
	{
		impl->drawListActive = false;
	}

	void Context::text(Vec2 position, std::string_view text, const Font& font, Texture texture, Color color)
	{
		if (text.empty() || font.glyphs.empty() || texture.id == 0)
			return;

		const Rect clip = impl->drawClip();
		const Vec2 origin = impl->toPixels(position);
		const float scale = impl->scale;
		const std::uint32_t packedColor = color.packed();
		GlyphLookup lookup{ font };
		impl->submit([&](DrawData& data)
		{
			float x = std::round(origin.x);
			float baseline = std::round(origin.y + font.ascent * scale);
			const auto base = data.vertices.size();
			std::size_t next = base;
			for (std::size_t i = 0; i < text.size();)
			{
				std::uint32_t codepoint = static_cast<unsigned char>(text[i]);
				if (codepoint < 128)
					++i;
				else
					codepoint = decodeUtf8(text, i);
				if (codepoint == '\n')
				{
					x = std::round(origin.x);
					baseline = std::round(baseline + font.lineHeight * scale);
					continue;
				}

				const Glyph* glyph = lookup(codepoint);
				if (!glyph)
					continue;

				const float left = x + glyph->offset.x * scale;
				x += lookup.advance(*glyph, text, i) * scale;
				if (glyph->size.x <= 0 || glyph->size.y <= 0 || left - 1 >= clip.right())
					continue;
				const float right = left + glyph->size.x * scale;
				const float top = baseline + glyph->offset.y * scale;
				const float bottom = top + glyph->size.y * scale;
				if (right + 1 <= clip.x || bottom + 1 <= clip.y || top - 1 >= clip.bottom())
					continue;
				if (next == data.vertices.size())
					data.vertices.resize(next + 4 * std::min<std::size_t>(128, text.size() - i + 1));
				const Rect uv = glyph->uv;
				Vertex* out = data.vertices.data() + next;
				out[0] = { { left, top }, { uv.x, uv.y }, packedColor };
				out[1] = { { right, top }, { uv.right(), uv.y }, packedColor };
				out[2] = { { right, bottom }, { uv.right(), uv.bottom() }, packedColor };
				out[3] = { { left, bottom }, { uv.x, uv.bottom() }, packedColor };
				next += 4;
			}
			if (next == base)
				return;
			data.vertices.resize(next);
			const auto start = data.indices.size();
			data.indices.resize(start + (next - base) / 4 * 6);
			Index* out = data.indices.data() + start;
			std::size_t v = base;
#if defined(_M_X64) || defined(__SSE2__)
			const __m128i first = _mm_setr_epi32(0, 1, 2, 0);
			const __m128i middle = _mm_setr_epi32(2, 3, 4, 5);
			const __m128i last = _mm_setr_epi32(6, 4, 6, 7);
			for (; v + 8 <= next; v += 8)
			{
				const __m128i offset = _mm_set1_epi32(static_cast<int>(v));
				_mm_storeu_si128(reinterpret_cast<__m128i*>(out), _mm_add_epi32(offset, first));
				_mm_storeu_si128(reinterpret_cast<__m128i*>(out + 4), _mm_add_epi32(offset, middle));
				_mm_storeu_si128(reinterpret_cast<__m128i*>(out + 8), _mm_add_epi32(offset, last));
				out += 12;
			}
#endif
			for (; v < next; v += 4)
			{
				detail::writeQuadIndices(out, static_cast<Index>(v));
				out += 6;
			}
		}, texture.id, clip);
	}

	void Context::text(std::string_view value)
	{
		text(value, impl->theme.colors.text);
	}

	void Context::text(std::string_view value, Color color)
	{
		layoutText(value, color, *impl->activeFont);
	}

	void Context::layoutText(std::string_view value, Color color, const Typeface& face)
	{
		if (value.empty() || face.font.glyphs.empty())
			return;

		const Vec2 size = measureText(value, face.font);
		impl->alignCursorX(size.x);
		if (impl->textVisible(face, impl->cursorPosition.y, size.y))
			text(impl->cursorPosition, value, face.font, face.texture, color);
		advanceCursor(size);
	}

	void Context::heading(std::string_view value)
	{
		const auto& face = impl->face(FontRole::heading);
		layoutText(value, impl->theme.colors.accent, face);
	}

	void Context::caption(std::string_view value)
	{
		const auto& face = impl->face(FontRole::caption);
		layoutText(value, impl->theme.colors.textDisabled, face);
	}

	void Context::label(std::string_view caption)
	{
		const auto& face = impl->widgetFont(FontRole::caption);
		layoutText(caption, impl->theme.colors.textDisabled, face);
	}

	void Context::label(std::string_view caption, std::string_view value)
	{
		if (caption.empty())
			return text(value);
		if (value.empty())
			return label(caption);
		if (impl->activeFont->font.glyphs.empty())
			return;

		const auto& face = impl->widgetFont(FontRole::caption);
		const Vec2 captionSize = measureText(caption, face.font);
		const Vec2 valueSize = measureText(value);
		const float offset = captionSize.x + impl->theme.spacing.itemSpacing.x;
		const float ascentDelta = impl->activeFont->font.ascent - face.font.ascent;
		const float captionY = std::max(0.0f, ascentDelta);
		const float valueY = std::max(0.0f, -ascentDelta);
		const Vec2 size{ offset + valueSize.x, std::max(captionY + captionSize.y, valueY + valueSize.y) };
		impl->alignCursorX(size.x);
		const Vec2 position = impl->cursorPosition;
		if (impl->textVisible(face, position.y + captionY, captionSize.y))
			text({ position.x, position.y + captionY }, caption, face.font, face.texture, impl->theme.colors.textDisabled);
		if (impl->textVisible(*impl->activeFont, position.y + valueY, valueSize.y))
			text({ position.x + offset, position.y + valueY }, value,
				impl->activeFont->font, impl->activeFont->texture, impl->theme.colors.text);
		advanceCursor(size);
	}

	Vec2 Context::measureText(std::string_view value) const noexcept
	{
		return measureText(value, impl->activeFont->font);
	}

	Vec2 Context::measureText(std::string_view value, FontRole role) const noexcept
	{
		return measureText(value, impl->face(role).font);
	}

	bool Context::button(Rect rect, std::string_view label, const Font& font, Texture texture, const Theme& theme)
	{
		return textButton(rect, label, font, texture, theme, nullptr);
	}

	Context::ButtonState Context::buttonBehavior(Rect rect, std::string_view key)
	{
		bool clicked = false;
		const Rect clip = impl->currentClip();
		const bool visible = rect.width > 0 && rect.height > 0 && clip.width > 0 && clip.height > 0 &&
			Impl::visible(impl->toPixels(rect), clip);
		if (!visible && !impl->activeId)
			return {};

		const Id buttonId = id(key);
		const bool hovered = visible && hitTest(rect) && (activeId() == 0 || activeId() == buttonId);

		if (hovered)
		{
			setHoveredId(buttonId);
			setWantCaptureMouse(true);
			setMouseCursor(Cursor::hand);
			if (mouseButtonPressed(MouseButton::left))
				captureMouse(buttonId);
		}

		if (impl->activeId == buttonId)
			impl->activeIdSeen = true;

		if (activeId() == buttonId && mouseButtonReleased(MouseButton::left))
		{
			clicked = hovered;
			releaseMouseCapture(buttonId);
		}

		return { visible, hovered, activeId() == buttonId, clicked, buttonId };
	}

	Context::Interaction Context::interaction(Id widget, bool hovered, bool held, int selection)
	{
		const auto& motion = impl->theme.motion;
		const float selected = float(selection > 0);
		if (!motion.enabled || !(motion.speed > 0))
			return { float(hovered), float(held), selected };

		const bool passive = !hovered && !held && selection < 0;
		const auto frame = impl->frameIndex;
		if (passive && frame - impl->lastInteractionFrame > 1)
			return {};
		const Id key = widget ^ kInteractionTag;
		auto it = passive ? impl->animations.find(key)
			: impl->animations.try_emplace(key, AnimationState{ .selection = selected }, frame - 1).first;
		if (it == impl->animations.end())
			return {};
		auto& entry = it->second;
		auto& state = entry.state;
		if (entry.lastFrame != frame)
		{
			if (passive && ((!state.hover && !state.press) || frame - entry.lastFrame > 1))
				return {};
			if (frame - entry.lastFrame > 1)
				state = { .selection = selected };
			entry.lastFrame = frame;
			++impl->animationsSeen;
			if (!hovered && !held && !state.hover && !state.press && state.selection == selected)
				return { 0, 0, selected };
			const float dt = impl->frameDelta * motion.speed;
			state.hover = approach(state.hover, hovered, dt, motion.hoverDuration);
			state.press = approach(state.press, held, dt, motion.pressDuration);
			if (selection >= 0)
				state.selection = approach(state.selection, selection != 0, dt, motion.toggleDuration);
			else if (state.hover > 0 || state.press > 0)
				impl->lastInteractionFrame = frame;
		}
		return { ease(Easing::outQuad, state.hover), ease(Easing::outQuad, state.press),
			ease(Easing::smoothstep, state.selection) };
	}

	Color Context::buttonColor(ButtonState state, const Theme::Colors& colors)
	{
		const auto t = interaction(state.id, state.hovered, state.held);
		return mix(mix(colors.button, colors.buttonHovered, t.hover), colors.buttonActive, t.press);
	}

	void Context::drawHighlight(Rect bounds, Interaction motion, float rounding)
	{
		const float opacity = std::max(motion.hover, motion.press);
		if (opacity <= 0)
			return;
		const auto& colors = impl->theme.colors;
		Color highlight = mix(colors.buttonHovered, colors.buttonActive, motion.press);
		highlight.a *= opacity;
		fillRect(bounds, highlight, rounding);
	}

	bool Context::buttonFrame(Rect rect, std::string_view key, const Theme& theme, bool& clicked)
	{
		const ButtonState state = buttonBehavior(rect, key);
		clicked = state.clicked;
		if (!state.visible)
			return false;

		if (theme.glassInputs)
		{
			const auto t = interaction(state.id, state.hovered, state.held);
			glassField(rect, t.hover, t.press, theme);
		}
		else
			fillRect(rect, buttonColor(state, theme.colors), theme.rounding.frame);

		return true;
	}

	bool Context::textButton(Rect rect, std::string_view label, const Font& font, Texture texture,
		const Theme& theme, const Vec2* measured)
	{
		bool clicked;
		if (!buttonFrame(rect, label, theme, clicked))
			return clicked;

		const Vec2 textSize = measured ? *measured : measureText(label, font);
		const bool overflow = textSize.x > rect.width || textSize.y > rect.height;
		if (overflow)
			pushClipRect(rect);
		text({
			rect.x + (rect.width - textSize.x) * 0.5f,
			rect.y + (rect.height - textSize.y) * 0.5f
		}, label, font, texture, theme.colors.text);
		if (overflow)
			popClipRect();

		return clicked;
	}

	bool Context::button(Vec2 size, std::string_view label, const Font& font, Texture texture, const Theme& theme)
	{
		impl->alignCursorX(size.x);
		const Vec2 position = impl->cursorPosition;
		const bool clicked = button({ position.x, position.y, size.x, size.y }, label, font, texture, theme);
		advanceCursor(size);
		return clicked;
	}

	bool Context::button(Vec2 size, std::string_view label)
	{
		return button(size, label, impl->activeFont->font, impl->activeFont->texture, impl->theme);
	}

	bool Context::button(std::string_view label)
	{
		if (impl->activeFont->font.glyphs.empty() || label.empty())
			return false;

		const Vec2 measured = measureText(label);
		const Vec2 size = measured + impl->theme.spacing.framePadding * 2.0f;
		impl->alignCursorX(size.x);
		const Vec2 position = impl->cursorPosition;
		const bool clicked = textButton({ position.x, position.y, size.x, size.y }, label,
			impl->activeFont->font, impl->activeFont->texture, impl->theme, &measured);
		advanceCursor(size);
		return clicked;
	}

	void Context::setIconFont(const Font& font, Texture texture)
	{
		impl->iconFont = font;
		impl->iconTexture = texture;
	}

	bool Context::iconButton(Vec2 size, std::string_view key, std::uint32_t icon)
	{
		impl->alignCursorX(size.x);
		const Rect rect{ impl->cursorPosition.x, impl->cursorPosition.y, size.x, size.y };
		advanceCursor(size);
		if (!impl->iconTexture.id)
			return false;
		const Glyph* glyph = findGlyph(impl->iconFont, icon);
		if (!glyph || glyph->size.x <= 0 || glyph->size.y <= 0)
			return false;

		bool clicked;
		if (!buttonFrame(rect, key, impl->theme, clicked))
			return clicked;

		drawIcon(rect, *glyph, impl->theme.colors.text);
		return clicked;
	}

	void Context::drawIcon(Rect rect, const Glyph& glyph, Color color)
	{
		const Vec2 size{ rect.width, rect.height };
		const float fit = std::min({ 1.0f, size.x / glyph.size.x, size.y / glyph.size.y });
		const Vec2 extent = glyph.size * fit;
		const Vec2 offset = (size - extent) * 0.5f - glyph.inkCenterOffset * fit;
		const Rect quad = impl->toPixels(Rect{
			rect.x + offset.x, rect.y + offset.y,
			extent.x, extent.y });
		impl->submit([&](DrawData& data)
		{
			detail::addTexturedQuad(data, quad, glyph.uv, color.packed());
		}, impl->iconTexture.id);
	}

	bool Context::iconButton(std::string_view key, std::uint32_t icon)
	{
		const float side = std::max(lineHeight(), impl->iconFont.size)
			+ impl->theme.spacing.framePadding.y * 2.0f;
		return iconButton({ side, side }, key, icon);
	}

	bool Context::checkbox(std::string_view label, bool& value, std::uint32_t icon)
	{
		return booleanControl(label, value, false, icon);
	}

	bool Context::toggle(std::string_view label, bool& value, std::uint32_t icon)
	{
		return booleanControl(label, value, true, icon);
	}

	const Glyph* Context::controlIcon(std::uint32_t icon) const noexcept
	{
		if (!icon || !impl->iconTexture.id)
			return nullptr;
		const Glyph* glyph = findGlyph(impl->iconFont, icon);
		return glyph && glyph->size.x > 0 && glyph->size.y > 0 ? glyph : nullptr;
	}

	bool Context::booleanControl(std::string_view label, bool& value, bool isSwitch, std::uint32_t icon)
	{
		if (!impl->sections.empty() && impl->layoutStack.size() == impl->sections.back().saved.layoutStackSize + 1)
			return settingControl(label, nullptr, &value, isSwitch, icon);

		const Vec2 caption = measureText(label);
		const float height = std::max(16.0f, lineHeight());
		const float width = isSwitch ? height * 1.8f : height;
		const Glyph* glyph = controlIcon(icon);
		const float offset = width + (label.empty() && !glyph ? 0.0f : impl->theme.spacing.itemSpacing.x);
		const float iconWidth = glyph ? (label.empty() ? 16.0f : 24.0f) : 0.0f;
		const Vec2 size{ offset + iconWidth + caption.x, std::max(height, caption.y) };
		impl->alignCursorX(size.x);
		const Vec2 origin = impl->cursorPosition;
		const ButtonState state = buttonBehavior({ origin.x, origin.y, size.x, size.y }, label);
		advanceCursor(size);
		if (!state.visible)
			return false;
		if (state.clicked)
			value = !value;

		const float centerY = origin.y + size.y * 0.5f;
		const Color tint = drawBoolean({ origin.x, centerY - height * 0.5f, width, height }, value, isSwitch, state);
		if (glyph)
			drawIcon({ origin.x + offset, centerY - 8, 16, 16 }, *glyph, tint);
		text({ origin.x + offset + iconWidth, centerY - caption.y * 0.5f }, label, impl->activeFont->font, impl->activeFont->texture, tint);
		return state.clicked;
	}

	Color Context::drawBoolean(Rect frame, bool value, bool isSwitch, ButtonState state)
	{
		const auto& colors = impl->theme.colors;
		const float width = frame.width;
		const float height = frame.height;
		const float radius = height * 0.5f;
		const float centerY = frame.y + radius;
		const float rounding = isSwitch ? radius : std::min(radius, impl->theme.rounding.frame);
		const auto t = interaction(state.id, state.hovered, state.held, value);
		const Color base = mix(colors.border, colors.accent, t.selection);
		Color background = base;
		if (t.hover > 0 || t.press > 0)
		{
			background = mix(mix(base, colors.text, 0.15f * t.hover), mix(base, colors.buttonActive, 0.45f), t.press);
			background.a = base.a;
		}
		accentGlow(frame, t.selection);
		const Color label = mix(colors.textDisabled, colors.text, t.selection);
		if (isSwitch && impl->theme.liquidToggles)
		{
			const Color top = mix(background, colors.text, 0.09f);
			const Color bottom = mix(background, colors.glass, 0.20f);
			fillRect(frame, Gradient{ top, top, bottom, bottom }, radius);
			const float travel = 4 * t.selection * (1 - t.selection);
			const float size = radius * (0.73f + 0.04f * t.hover);
			const float halfWidth = size + radius * (0.24f * travel + 0.10f * t.press);
			const float halfHeight = size - radius * 0.05f * travel;
			const float x = std::lerp(frame.x + radius, frame.right() - radius, t.selection);
			const Rect thumb{ x - halfWidth, centerY - halfHeight, 2 * halfWidth, 2 * halfHeight };
			const Color pearl = mix(colors.textDisabled, colors.text, 0.46f + 0.54f * t.selection);
			const Color shade = mix(pearl, background, 0.25f);
			if (impl->theme.shadows.enabled)
			{
				Color shadeBelow = colors.popupShadow;
				shadeBelow.a *= 0.55f;
				fillRect({ thumb.x, thumb.y + 1, thumb.width, thumb.height }, shadeBelow, halfHeight);
			}
			fillRect(thumb, Gradient{ pearl, pearl, shade, shade }, halfHeight);
			return label;
		}

		fillRect(frame, background, rounding);
		if (isSwitch)
			fillCircle({ std::lerp(frame.x + radius, frame.right() - radius, t.selection), centerY },
				radius * 0.72f, colors.text);
		else if (t.selection > 0)
		{
			Color ink = colors.text;
			ink.a *= t.selection;
			const float thickness = height * 0.12f;
			const Vec2 joint{ frame.x + width * 0.42f, frame.y + height * 0.70f };
			line({ frame.x + width * 0.21f, centerY }, joint, ink, thickness);
			line(joint, { frame.x + width * 0.80f, frame.y + height * 0.30f }, ink, thickness);
		}
		return label;
	}

	template <typename T>
	bool Context::slider(std::string_view label, T& value, T minValue, T maxValue,
		std::string_view suffix, int precision)
	{
		const float width = contentRegionAvail().x;
		const float lineHeight = std::max(1.0f, this->lineHeight());
		const Vec2 origin = impl->cursorPosition;
		const Rect row{ origin.x, origin.y, width, lineHeight + 24.0f };
		const Rect trackHit{ origin.x, row.bottom() - 20.0f, width, 20.0f };
		advanceCursor({ width, row.height });

		const Rect clip = impl->currentClip();
		const bool visible = width > 0 && clip.width > 0 && clip.height > 0 &&
			Impl::visible(impl->toPixels(row), clip);
		if (!visible && !impl->activeId)
			return false;

		const Id sliderId = id(label);
		const bool enabled = width > 12.0f && minValue < maxValue &&
			std::isfinite(minValue) && std::isfinite(maxValue);
		const bool hovered = enabled && visible && !impl->activeId && hitTest(trackHit);
		if (hovered)
		{
			setHoveredId(sliderId);
			setWantCaptureMouse(true);
			setMouseCursor(Cursor::hand);
			if (mouseButtonPressed(MouseButton::left))
				captureMouse(sliderId);
		}

		const float start = origin.x + 6.0f;
		const float travel = width - 12.0f;
		const double range = static_cast<double>(maxValue) - minValue;
		bool changed = false;
		if (impl->activeId == sliderId)
		{
			impl->activeIdSeen = true;
			setWantCaptureMouse(true);
			setMouseCursor(Cursor::hand);
			if (enabled && visible)
			{
				const double t = std::clamp(static_cast<double>(mousePosition().x - start) / travel, 0.0, 1.0);
				double next = std::lerp(static_cast<double>(minValue), static_cast<double>(maxValue), t);
				if constexpr (std::is_integral_v<T>)
					next = std::round(next);
				const T result = static_cast<T>(next);
				changed = result != value;
				value = result;
			}
			if (!enabled || mouseButtonReleased(MouseButton::left) || !mouseButtonDown(MouseButton::left))
				releaseMouseCapture(sliderId);
		}
		if (!visible)
			return changed;

		const auto& colors = impl->theme.colors;
		const Font& font = impl->activeFont->font;
		const Texture texture = impl->activeFont->texture;
		char buffer[64];
		std::to_chars_result formatted;
		if constexpr (std::is_integral_v<T>)
			formatted = std::to_chars(buffer, buffer + sizeof(buffer), value);
		else
			formatted = std::to_chars(buffer, buffer + sizeof(buffer), value,
				std::chars_format::fixed, std::clamp(precision, 0, 9));
		const std::string_view number(buffer, static_cast<std::size_t>(formatted.ptr - buffer));
		const float suffixX = row.right() - measureText(suffix).x;
		const float numberX = suffixX - measureText(number).x;
		const float labelWidth = numberX - origin.x - impl->theme.spacing.itemSpacing.x;
		if (labelWidth > 0)
		{
			const bool overflow = measureText(label).x > labelWidth;
			if (overflow)
				pushClipRect({ origin.x, origin.y, labelWidth, lineHeight });
			text(origin, label, font, texture, colors.text);
			if (overflow)
				popClipRect();
		}
		if (numberX < origin.x)
			pushClipRect(row);
		text({ numberX, origin.y }, number, font, texture, colors.textDisabled);
		if (!suffix.empty())
			text({ suffixX, origin.y }, suffix, font, texture, colors.textDisabled);
		if (numberX < origin.x)
			popClipRect();

		if (travel <= 0.0f)
			return changed;
		const float ratio = enabled && std::isfinite(value)
			? static_cast<float>(std::clamp((static_cast<double>(value) - minValue) / range, 0.0, 1.0))
			: 0.0f;
		const float thumbX = start + travel * ratio;
		const float centerY = trackHit.y + 10.0f;
		const float split = ratio <= 0.0f ? origin.x : ratio >= 1.0f ? row.right() : thumbX;
		const auto t = interaction(sliderId, hovered, impl->activeId == sliderId);
		accentGlow({ thumbX - 6, centerY - 6, 12, 12 }, std::max(t.hover, t.press));
		if (ratio < 1.0f)
			fillRect({ split, centerY - 2.0f, row.right() - split, 4.0f }, colors.border, 2.0f);
		if (ratio > 0.0f)
			fillRect({ origin.x, centerY - 2.0f, split - origin.x, 4.0f }, colors.accent, 2.0f);
		fillCircle({ thumbX, centerY }, 6.0f + t.hover - t.press * 0.6f, colors.text);
		return changed;
	}

	bool Context::sliderInt(std::string_view label, int& value, int minValue, int maxValue,
		std::string_view suffix)
	{
		return slider(label, value, minValue, maxValue, suffix, 0);
	}

	bool Context::sliderFloat(std::string_view label, float& value, float minValue, float maxValue,
		std::string_view suffix, int precision)
	{
		return slider(label, value, minValue, maxValue, suffix, precision);
	}

	bool Context::combo(std::string_view label, int& selected, std::span<const std::string_view> items, float width)
	{
		return choiceField(label, selected, items, width, true);
	}

	bool Context::dropdown(std::string_view key, int& selected, std::span<const std::string_view> items, float width)
	{
		return choiceField(key, selected, items, width, false);
	}

	void Context::glassField(Rect field, float hover, float focus, const Theme& theme)
	{
		const auto& colors = theme.colors;
		const float radius = std::min(theme.rounding.frame, field.height * 0.5f);
		const Color tint = mix(colors.glass, colors.buttonHovered, hover);
		glass(field, mix(tint, colors.accent, 0.08f * focus), radius, theme.glass);
		strokeRect(field, mix(colors.border, colors.accent, focus), 1, radius);
	}

	void Context::fieldText(Rect bounds, std::string_view value, Color color)
	{
		fieldText(bounds, value, color, impl->activeFont->font, impl->activeFont->texture);
	}

	void Context::fieldText(Rect bounds, std::string_view value, Color color, const Font& font, Texture texture)
	{
		if (bounds.width <= 0.0f || value.empty())
			return;
		value = value.substr(0, value.find('\n'));
		const bool clipped = measureText(value, font).x > bounds.width;
		if (clipped)
			pushClipRect(bounds);
		text({ bounds.x, bounds.y + (bounds.height - font.lineHeight) * 0.5f }, value, font, texture, color);
		if (clipped)
			popClipRect();
	}

	bool Context::choiceField(std::string_view key, int& selected, std::span<const std::string_view> items,
		float width, bool showLabel)
	{
		const auto& theme = impl->theme;
		const auto& colors = theme.colors;
		const float height = std::max(theme.sizing.comboHeight, frameHeight());
		const float available = contentRegionAvail().x;
		if (width == -1)
			width = std::max(1.0f, theme.sizing.controlWidth);
		width = width > 0 ? std::min(width, available) : available;
		const float rowWidth = showLabel ? available : width;
		impl->alignCursorX(rowWidth);
		const Vec2 origin = impl->cursorPosition;
		const Rect field{ origin.x + rowWidth - width, origin.y, width, height };
		advanceCursor({ rowWidth, height });
		const Rect clip = impl->currentClip();
		const bool visible = clip.width > 0 && clip.height > 0 &&
			Impl::visible(impl->toPixels({ origin.x, origin.y, rowWidth, height }), clip);
		if (!visible && !impl->activeId)
			return false;

		const int count = static_cast<int>(items.size());
		const bool valid = selected >= 0 && selected < count;
		const bool enabled = count > 0 && width >= 24.0f;
		const auto state = buttonBehavior(enabled ? field : Rect{}, key);
		if (!visible)
			return false;
		if (showLabel)
			fieldText({ origin.x, origin.y, rowWidth - width - impl->theme.spacing.itemSpacing.x, height }, key, colors.text);
		if (width < 24.0f)
			return false;

		const Id popupId = state.id;
		if (state.clicked)
			openPopup(popupId);
		auto popup = std::find_if(impl->popups.begin(), impl->popups.end(),
			[popupId](const auto& entry) { return entry.id == popupId; });
		const bool open = enabled && state.visible && popup != impl->popups.end();
		if (theme.glassInputs)
		{
			const auto t = interaction(state.id, state.hovered, state.held);
			glassField(field, t.hover, open ? 1.0f : t.press, theme);
		}
		else
		{
			const float rounding = std::min(4.0f, theme.rounding.frame);
			fillRect(field, open ? colors.accent : colors.border, rounding);
			fillRect({ field.x + 1, field.y + 1, width - 2, height - 2 },
				buttonColor(state, colors), std::max(0.0f, rounding - 1));
		}
		fieldText({ field.x + 9, field.y, width - 31, height },
			valid ? items[selected] : std::string_view("-"), valid ? colors.text : colors.textDisabled);

		const float x = field.right() - 13.0f;
		const float y = field.y + height * 0.5f;
		const float dy = open ? -2.0f : 2.0f;
		impl->submitShape([&](DrawData& data)
		{
			const auto base = static_cast<Index>(data.vertices.size());
			const auto color = colors.textDisabled.packed();
			for (Vec2 point : { Vec2{ x - 2 * dy, y - dy }, Vec2{ x + 2 * dy, y - dy }, Vec2{ x, y + dy } })
				data.vertices.push_back({ impl->toPixels(point), impl->whiteUv, color });
			data.indices.insert(data.indices.end(), { base, base + 1, base + 2 });
		});
		if (!open)
			return false;

		const float displayHeight = impl->displaySize.y / impl->scale;
		const float below = displayHeight - field.bottom() - 4;
		const float above = field.y - 4;
		const int capacity = std::max(1, static_cast<int>((std::max(above, below) - 8) / height));
		const int rows = std::min({ count, 8, capacity });
		const float menuHeight = rows * height + 8;
		const bool flip = below < menuHeight && above > below;
		popup->openPosition = { field.x, flip ? field.y - menuHeight - 4 : field.bottom() + 4 };
		if (!beginPopup(popupId, { width, menuHeight }, { 4, 4 }))
			return false;

		const int choice = popupOptions(static_cast<std::size_t>(popup - impl->popups.begin()), items,
			selected, rows, height, state.clicked);
		const bool changed = choice >= 0 && choice != selected;
		if (choice >= 0)
			selected = choice;
		endPopup();
		return changed;
	}

	int Context::navigationBehavior(Id group, int& selected, Rect first, float step, int count, bool vertical)
	{
		const float distance = vertical ? mousePosition().y - first.y : mousePosition().x - first.x;
		int index = impl->pressedNavigationItem;
		if (!impl->activeId)
		{
			if (step <= 0 || distance < 0 || distance >= step * count)
				return -1;
			index = static_cast<int>(distance / step);
		}
		if (index < 0 || index >= count)
			return -1;

		if (vertical)
			first.y += index * step;
		else
			first.x += index * step;
		const std::uint64_t item = index;
		impl->idStack.push_back(hashBytes(group, &item, sizeof(item)));
		const auto state = buttonBehavior(first, {});
		popId();
		if (state.held)
			impl->pressedNavigationItem = index;
		if (state.clicked)
			selected = index;
		return state.hovered || state.held ? index : -1;
	}

	bool Context::tabs(std::string_view key, int& selected, std::span<const std::string_view> labels)
	{
		if (labels.empty())
			return false;

		const auto& theme = impl->theme;
		const Vec2 origin = impl->cursorPosition;
		const float width = contentRegionAvail().x;
		const float height = std::max(theme.sizing.tabHeight, frameHeight());
		const float step = width / static_cast<float>(labels.size());
		advanceCursor({ width, height });
		const Rect row{ origin.x, origin.y, width, height };
		const Rect clip = impl->currentClip();
		const bool visible = width > 0 && clip.width > 0 && clip.height > 0 && Impl::visible(impl->toPixels(row), clip);
		if (!visible && !impl->activeId)
			return false;

		const int before = selected;
		const Id group = id(key);
		const int hovered = navigationBehavior(group, selected, { origin.x, origin.y, step, height },
			step, static_cast<int>(labels.size()), false);
		if (!visible)
			return false;
		const auto& colors = theme.colors;
		fillRect({ origin.x, row.bottom() - 1, width, 1 }, colors.border);
		float indicator = static_cast<float>(selected);
		if (selected >= 0 && selected < static_cast<int>(labels.size()) && theme.motion.enabled && theme.motion.speed > 0)
		{
			auto& tab = animationState(group ^ kTabTag, { .selection = indicator, .visibility = 1, .value = indicator });
			if (tab.selection != indicator)
			{
				tab.value = std::lerp(tab.value, tab.selection, ease(Easing::outCubic, tab.visibility));
				tab.selection = indicator;
				tab.visibility = 0;
			}
			tab.visibility = approach(tab.visibility, true, impl->motionDelta(), theme.motion.tabDuration);
			indicator = std::clamp(std::lerp(tab.value, tab.selection, ease(Easing::outCubic, tab.visibility)),
				0.0f, static_cast<float>(labels.size() - 1));
		}
		for (int i = 0; i < static_cast<int>(labels.size()); ++i)
		{
			const Rect cell{ origin.x + i * step, origin.y, step, height };
			const bool active = selected == i;
			const auto t = interaction(hashBytes(group, &i, sizeof(i)), hovered == i, hovered == i && activeId());
			drawHighlight({ cell.x, cell.y, step, height - 2 }, t, theme.rounding.frame);
			if (active)
			{
				const Rect underline{ origin.x + indicator * step, row.bottom() - 2, step, 2 };
				accentGlow(underline, 0.65f);
				fillRect(underline, colors.accent);
			}
			const auto title = labels[i].substr(0, labels[i].find('\n'));
			const float labelWidth = measureText(title).x;
			const bool overflow = labelWidth > step;
			if (overflow)
				pushClipRect(cell);
			text({ cell.x + std::max(0.0f, (step - labelWidth) * 0.5f),
				cell.y + (height - lineHeight()) * 0.5f }, title, impl->activeFont->font,
				impl->activeFont->texture, mix(colors.textDisabled, colors.text, active ? 1.0f : t.hover));
			if (overflow)
				popClipRect();
		}
		return before != selected;
	}

	bool Context::sidebar(std::string_view key, int& selected, std::span<const std::uint32_t> icons)
	{
		if (icons.empty())
			return false;

		const auto& sizing = impl->theme.sizing;
		const float width = std::max(2.0f, sizing.sidebarWidth);
		constexpr float divider = 1.0f;
		const float side = std::clamp(sizing.sidebarItemSize, 1.0f, width - divider);
		const float step = side + std::max(0.0f, sizing.sidebarGap);
		const int count = static_cast<int>(icons.size());
		const Vec2 origin = impl->cursorPosition;
		const float height = std::max(contentRegionAvail().y, (count - 1) * step + side + 18.0f);
		advanceCursor({ width, height });
		const Rect rail{ origin.x, origin.y, width, height };
		const Rect clip = impl->currentClip();
		const bool visible = clip.width > 0 && clip.height > 0 && Impl::visible(impl->toPixels(rail), clip);
		if (!visible && !impl->activeId)
			return false;

		const auto itemRect = [&](int i)
		{
			return Rect{ origin.x + (width - divider - side) * 0.5f, origin.y + 9 + i * step, side, side };
		};
		const int first = std::clamp(static_cast<int>((clip.y / impl->scale - origin.y - 9) / step), 0, count);
		const int end = std::clamp(static_cast<int>((clip.bottom() / impl->scale - origin.y) / step) + 1, first, count);
		const int before = selected;
		const Id group = id(key);
		const int hovered = navigationBehavior(group, selected, itemRect(0), step, count, true);
		if (!visible)
			return false;

		const auto& colors = impl->theme.colors;
		fillRect(rail, colors.background);
		fillRect({ rail.right() - divider, rail.y, divider, height }, colors.border);
		for (int i = first; i < end; ++i)
		{
			const Rect item = itemRect(i);
			const bool active = selected == i;
			const auto t = interaction(hashBytes(group, &i, sizeof(i)), hovered == i, hovered == i && activeId(), active);
			const float emphasis = std::max(t.selection, t.hover);
			if (emphasis > 0)
			{
				Color highlight = mix(colors.buttonHovered, colors.accent, t.selection);
				highlight.a *= emphasis;
				accentGlow(item, t.selection * 1.5f);
				fillCircle({ item.x + side * 0.5f, item.y + side * 0.5f }, side * 0.5f - t.press, highlight);
			}
			const Glyph* glyph = findGlyph(impl->iconFont, icons[i]);
			if (impl->iconTexture.id && glyph && glyph->size.x > 0 && glyph->size.y > 0)
				drawIcon(item, *glyph, mix(colors.textDisabled, colors.text, emphasis));
		}
		return before != selected;
	}

	void Context::setClipboardCallbacks(std::function<std::string()> read, std::function<bool(std::string_view)> write)
	{
		impl->readClipboard = std::move(read);
		impl->writeClipboard = std::move(write);
	}

	bool Context::colorPicker(std::string_view label, Color& color)
	{
		return settingControl(label, &color, nullptr, false, 0);
	}

	bool Context::checkbox(std::string_view label, bool& value, Color& color, std::uint32_t icon)
	{
		return settingControl(label, &color, &value, false, icon);
	}

	bool Context::toggle(std::string_view label, bool& value, Color& color, std::uint32_t icon)
	{
		return settingControl(label, &color, &value, true, icon);
	}

	bool Context::settingControl(std::string_view label, Color* swatchColor, bool* value, bool isSwitch, std::uint32_t icon)
	{
		const float height = std::max({ 18.0f, impl->theme.sizing.rowHeight, lineHeight() });
		const Vec2 origin = impl->cursorPosition;
		const Rect row{ origin.x, origin.y, contentRegionAvail().x, height };
		advanceCursor({ row.width, height });
		const Rect clip = impl->currentClip();
		const bool visible = row.width > 0 && clip.width > 0 && clip.height > 0 &&
			Impl::visible(impl->toPixels(row), clip);
		if (!visible && !activeId())
			return false;

		const float center = row.y + height * 0.5f;
		const float gap = std::max(0.0f, impl->theme.spacing.itemSpacing.x);
		const float controlWidth = value ? (isSwitch ? 32.0f : 18.0f) : 0.0f;
		const bool showSwatch = swatchColor && row.width >= 26 + (value ? controlWidth + gap : 0);
		const Rect swatch{ row.right() - 26, center - 9, 26, 18 };
		float labelRight = showSwatch ? swatch.x - gap : row.right();
		const auto& colors = impl->theme.colors;
		Color tint = colors.text;
		bool changed = false;
		if (value)
		{
			const Rect control{ labelRight - controlWidth, center - 9, controlWidth, 18 };
			const auto state = buttonBehavior(visible && control.x >= row.x
				? Rect{ row.x, row.y, control.right() - row.x, height } : Rect{}, label);
			if (state.clicked)
			{
				*value = !*value;
				changed = true;
			}
			if (state.visible)
				tint = drawBoolean(control, *value, isSwitch, state);
			labelRight = control.x - gap;
		}

		if (visible)
		{
			float x = row.x;
			if (icon && labelRight - x >= 24)
			{
				if (const Glyph* glyph = controlIcon(icon))
				{
					drawIcon({ x, center - 8, 16, 16 }, *glyph, tint);
					x += 24;
				}
			}
			fieldText({ x, row.y, labelRight - x, height }, label, tint);
		}
		if (!swatchColor)
			return changed;

		Color& color = *swatchColor;
		pushId(label);
		const auto button = buttonBehavior(visible && showSwatch ? swatch : Rect{}, "swatch");
		const Id popupId = id("color popup");
		popId();
		if (!visible || !showSwatch)
			return changed;
		if (button.clicked)
			openPopup(popupId);
		auto popup = std::find_if(impl->popups.begin(), impl->popups.end(),
			[popupId](const auto& entry) { return entry.id == popupId; });
		const bool open = popup != impl->popups.end();
		const auto swatchMotion = interaction(button.id, button.hovered || open, button.held);
		fillRect(swatch, mix(colors.border, colors.text, swatchMotion.hover), 3);
		const Rect chip{ swatch.x + 1, swatch.y + 1, 24, 16 };
		if (color.a < 1)
		{
			for (int i = 0; i < 3; ++i)
				fillRect({ chip.x + i * 8, chip.y + (i % 2) * 8, 8, 8 }, colors.textDisabled);
		}
		fillRect(chip, color, 2);
		if (!open)
			return changed;

		if (button.clicked)
			popup->originalColor = color;
		const Vec2 display = impl->displaySize / impl->scale;
		const float fieldHeight = std::max(impl->theme.sizing.fieldHeight, frameHeight());
		const float width = std::min(272.0f, display.x);
		const float planeHeight = std::min(164.0f, display.y - fieldHeight - 140);
		if (width < 140 || planeHeight < 48)
			return changed;
		const Vec2 size{ width, planeHeight + fieldHeight + 140 };
		const float below = display.y - swatch.bottom() - 5;
		const bool flip = below < size.y && swatch.y - 5 > below;
		popup->openPosition = { swatch.right() - width, flip ? swatch.y - size.y - 5 : swatch.bottom() + 5 };
		if (beginPopup(popupId, size, { 4, 4 }))
		{
			const Rect area = contentRegion();
			const Rect panel{ area.x + 12, area.y + 8, area.width - 24, area.height - 16 };
			setContentRegion(panel);
			const Rect reset{ panel.right() - 51, panel.y, 51, 24 };
			const auto restore = buttonBehavior(reset, "reset");
			const Color original = popup->originalColor;
			if (restore.clicked)
			{
				changed |= color.r != original.r || color.g != original.g || color.b != original.b || color.a != original.a;
				color = original;
			}
			setCursorPosition({ panel.x, panel.y + 40 });
			changed |= pickerBody("picker", color, planeHeight, false);
			fieldText({ panel.x, panel.y, panel.width - 109, 24 }, label, colors.text);
			const Vec2 oldCenter{ reset.x - 39, panel.y + 12 };
			const Vec2 newCenter{ reset.x - 21, oldCenter.y };
			fillCircle(oldCenter, 10, colors.border);
			fillCircle(oldCenter, 9, original);
			fillCircle(newCenter, 12, colors.window);
			fillCircle(newCenter, 10, colors.border);
			fillCircle(newCenter, 9, color);
			fillRect(reset, buttonColor(restore, colors), 5);
			const float inset = std::max(0.0f, (reset.width - measureText("reset").x) * 0.5f);
			fieldText({ reset.x + inset, reset.y, reset.width - inset, reset.height }, "reset", colors.text);
			endPopup();
		}
		return changed;
	}

	bool Context::colorDrag(Id control, bool hovered)
	{
		if ((!activeId() || activeId() == control) && hovered)
		{
			setHoveredId(control);
			if (mouseButtonPressed(MouseButton::left))
				captureMouse(control);
		}
		const bool held = activeId() == control;
		if (held || hoveredId() == control)
		{
			setWantCaptureMouse(true);
			setMouseCursor(Cursor::crosshair);
		}
		if (held)
		{
			impl->activeIdSeen = true;
			if (mouseButtonReleased(MouseButton::left) || !mouseButtonDown(MouseButton::left))
				releaseMouseCapture(control);
		}
		return held;
	}

	void Context::editHex(Id stateId, Color& color, Rect hex)
	{
		auto& state = impl->pickers.at(stateId);
		const Id hexId = id("hex");
		const bool editing = focusedId() == hexId;
		if (!editing || (mouseButtonPressed(MouseButton::left) && !hitTest(hex)))
		{
			state.format(color);
			state.beforeEdit = color;
		}
		if (editField("hex", state.hex, {}, nullptr, &hex))
		{
			std::string_view digits(state.hex);
			if (digits.starts_with('#'))
				digits.remove_prefix(1);
			std::uint32_t rgb = 0;
			if (digits.size() == 6 && std::from_chars(digits.data(), digits.data() + 6, rgb, 16).ec == std::errc{})
				color = Color::hex(rgb, color.a);
		}
		if (editing && keyPressed(Key::escape))
			color = state.beforeEdit;
		state.sync(color);

	}

	bool Context::inlineColorPicker(std::string_view key, Color& color, float height)
	{
		return pickerBody(key, color, height, true);
	}

	bool Context::pickerBody(std::string_view key, Color& color, float height, bool showPreview)
	{
		const Vec2 origin = impl->cursorPosition;
		const float width = contentRegionAvail().x;
		height = std::max(48.0f, height);
		const float fieldHeight = std::max(impl->theme.sizing.fieldHeight, frameHeight());
		const Rect bounds{ origin.x, origin.y, width, height + fieldHeight + 76 };
		advanceCursor({ width, bounds.height });
		const Rect clip = impl->currentClip();
		const bool visible = width >= 64 && clip.width > 0 && clip.height > 0 &&
			Impl::visible(impl->toPixels(bounds), clip);
		if (!visible && !activeId() && !focusedId())
			return false;

		pushId(key);
		const Id hexId = id("hex");
		const Id svId = id("sv");
		const Id hueId = id("hue");
		const Id alphaId = id("alpha");
		if (!visible)
		{
			releaseKeyboardCapture(hexId);
			for (Id control : { hexId, svId, hueId, alphaId })
				releaseMouseCapture(control);
			popId();
			return false;
		}

		auto& state = impl->pickers[svId];
		const Color before = color;
		state.sync(color);
		const Rect plane{ origin.x, origin.y, width, height };
		const Rect hue{ origin.x, plane.bottom() + 20, width, 10 };
		const Rect alpha{ origin.x, hue.y + 26, width, 10 };
		const Rect hex{ origin.x, plane.bottom() + 76, width - (showPreview ? 44 : 0), fieldHeight };
		const auto trackHit = [&](Rect track)
		{
			return hitTest({ track.x - 8, track.y - 7, track.width + 16, 24 });
		};
		const Vec2 mouse = mousePosition();
		const Vec2 marker{ plane.x + width * state.saturation, plane.y + height * (1 - state.brightness) };
		if (colorDrag(svId, hitTest(plane) || hitTest({ marker.x - 9, marker.y - 9, 18, 18 })))
		{
			state.saturation = std::clamp((mouse.x - plane.x) / plane.width, 0.0f, 1.0f);
			state.brightness = 1 - std::clamp((mouse.y - plane.y) / height, 0.0f, 1.0f);
			state.update(color);
		}
		if (colorDrag(hueId, trackHit(hue)))
		{
			state.hue = 6 * std::clamp((mouse.x - hue.x) / width, 0.0f, 1.0f);
			state.update(color);
		}
		if (colorDrag(alphaId, trackHit(alpha)))
			color.a = std::clamp((mouse.x - alpha.x) / width, 0.0f, 1.0f);

		editHex(svId, color, hex);

		const Color white{ 1, 1, 1 };
		const Color black{};
		const auto& colors = impl->theme.colors;
		const Color clear{ 0, 0, 0, 0 };
		const Color shadowEdge{ colors.pickerShadow.r, colors.pickerShadow.g, colors.pickerShadow.b, 0 };
		const Color pure = state.tint();
		fillRect(plane, Gradient{ white, pure, pure, white });
		fillRect(plane, Gradient{ clear, clear, black, black });
		for (int i = 0; i < 6; ++i)
		{
			const Color a = hueStops[i];
			const Color b = hueStops[i + 1];
			fillRect({ hue.x + width * i / 6, hue.y, width / 6, hue.height }, Gradient{ a, b, b, a });
		}

		const auto handle = [&](Vec2 center, float radius)
		{
			fillCircle(center + Vec2{ 1, 2 }, radius + 7, colors.pickerShadow, shadowEdge);
			fillCircle(center, radius, white);
		};
		handle({ plane.x + width * state.saturation, plane.y + height * (1 - state.brightness) }, 9);
		const float hueX = hue.x + width * state.hue / 6;
		fillRect({ hueX - 8, hue.y - 7, 16, 26 }, colors.hueShadow, 8);
		fillRect({ hueX - 7, hue.y - 7, 14, 24 }, white, 7);
		fillRect({ hueX - 3.5f, hue.y - 3.5f, 7, 17 }, pure, 3.5f);

		if (showPreview)
		{
			const Rect preview{ hex.right() + 8, hex.y, 36, fieldHeight };
			fillRect(preview, colors.border, 4);
			fillRect({ preview.x + 1, preview.y + 1, preview.width - 2, preview.height - 2 }, color, 3);
		}
		fillRect(alpha, colors.checkerLight);
		const int cells = std::max(1, static_cast<int>(width / 5));
		const float cell = width / cells;
		for (int i = 0; i < cells; ++i)
			fillRect({ alpha.x + i * cell, alpha.y + (i % 2) * 5, cell, 5 }, colors.checkerDark);
		const Color transparent{ color.r, color.g, color.b, 0 };
		const Color opaque{ color.r, color.g, color.b, 1 };
		fillRect(alpha, Gradient{ transparent, opaque, opaque, transparent });
		handle({ alpha.x + width * color.a, alpha.y + 5 }, 8);
		popId();
		return before.r != color.r || before.g != color.g || before.b != color.b || before.a != color.a;
	}

	struct Context::NumericInput
	{
		double value;
		double minimum;
		double maximum;
		double step;
		int precision;

		void format(std::string& buffer) const
		{
			char digits[64];
			const auto result = std::to_chars(digits, digits + sizeof(digits), value,
				std::chars_format::fixed, std::max(0, precision));
			buffer.assign(digits, result.ptr);
		}

		bool accept(std::string_view current, std::size_t start, std::size_t length, std::string_view input)
		{
			char digits[64];
			if (input.size() > sizeof(digits) - (current.size() - length))
				return false;
			auto end = std::copy_n(current.begin(), start, digits);
			end = std::copy(input.begin(), input.end(), end);
			end = std::copy(current.begin() + start + length, current.end(), end);
			bool decimal = false;
			bool hasDigits = false;
			for (auto it = digits; it != end; ++it)
			{
				if (*it >= '0' && *it <= '9')
					hasDigits = true;
				else if (*it == '.' && precision >= 0 && !decimal)
					decimal = true;
				else if (*it != '-' || it != digits || minimum >= 0)
					return false;
			}
			if (!hasDigits)
				return true;
			double parsed = 0;
			const auto result = std::from_chars(digits, end, parsed, std::chars_format::fixed);
			if (result.ec != std::errc{} || result.ptr != end)
				return false;
			value = std::clamp(parsed, minimum, maximum);
			return true;
		}
	};

	bool Context::inputInt(std::string_view label, int& value, int minValue, int maxValue, int step)
	{
		if (minValue > maxValue)
			std::swap(minValue, maxValue);
		NumericInput number{ double(value), double(minValue), double(maxValue), std::abs(double(step)), -1 };
		editField(label, impl->numberPreview, {}, &number);
		const int result = static_cast<int>(number.value);
		const bool changed = result != value;
		value = result;
		return changed;
	}

	bool Context::inputFloat(std::string_view label, float& value, float minValue, float maxValue,
		float step, int precision)
	{
		if (minValue > maxValue)
			std::swap(minValue, maxValue);
		if (!std::isfinite(minValue) || !std::isfinite(maxValue) || !std::isfinite(step))
			return false;
		NumericInput number{ std::isfinite(value) ? value : std::clamp(0.0f, minValue, maxValue),
			minValue, maxValue, std::abs(step), std::clamp(precision, 0, 9) };
		editField(label, impl->numberPreview, {}, &number);
		const float result = static_cast<float>(number.value);
		const bool changed = result != value;
		value = result;
		return changed;
	}

	bool Context::inputText(std::string_view key, std::string& value, std::string_view placeholder)
	{
		return editField(key, value, placeholder, nullptr);
	}

	bool Context::editField(std::string_view key, std::string& buffer, std::string_view placeholder, NumericInput* number,
		const Rect* hexField)
	{
		const auto& theme = impl->theme;
		const auto& colors = theme.colors;
		const auto& font = impl->activeFont->font;
		const float height = hexField ? hexField->height : std::max(theme.sizing.fieldHeight, frameHeight());
		const Vec2 origin = impl->cursorPosition;
		const float available = contentRegionAvail().x;
		const float width = number ? std::min(std::max(1.0f, theme.sizing.controlWidth), available) : available;
		const Rect field = hexField ? *hexField : Rect{ origin.x + available - width, origin.y, width, height };
		if (!hexField)
			advanceCursor({ available, height });
		const Rect clip = impl->currentClip();
		const float pad = std::max(2.0f, theme.spacing.framePadding.x);
		const Rect inner{ field.x + pad, field.y + 1, field.width - pad * 2, height - 2 };
		if (inner.width < 2 || clip.width <= 0 || clip.height <= 0 ||
			!Impl::visible(impl->toPixels(field), clip))
		{
			if (impl->focusedId || impl->activeId)
			{
				const Id fieldId = id(key);
				releaseKeyboardCapture(fieldId);
				releaseMouseCapture(fieldId);
			}
			return false;
		}

		const Id fieldId = id(key);
		if (number)
			fieldText({ origin.x, origin.y, available - width - impl->theme.spacing.itemSpacing.x, height }, key, colors.text);

		auto& edit = impl->edit;
		const bool wasFocused = focusedId() == fieldId && edit.owner == fieldId;
		const bool hovered = hitTest(field) && (!activeId() || activeId() == fieldId);
		const bool pressed = mouseButtonPressed(MouseButton::left);
		const bool shift = (keyMods() & KeyMods::shift) != KeyMods::none;
		const bool ctrl = (keyMods() & (KeyMods::ctrl | KeyMods::alt)) == KeyMods::ctrl;
		if (hovered)
		{
			setHoveredId(fieldId);
			setWantCaptureMouse(true);
			setMouseCursor(Cursor::text);
			if (pressed)
			{
				captureKeyboard(fieldId);
				captureMouse(fieldId);
			}
		}
		else if (pressed)
			releaseKeyboardCapture(fieldId);

		const bool editingNumber = number && focusedId() == fieldId;
		std::string& value = editingNumber ? impl->numberBuffer : buffer;
		if (number && (!editingNumber || !wasFocused))
		{
			number->format(value);
			if (editingNumber)
			{
				impl->originalNumber = number->value;
				edit = {};
			}
		}

		bool changed = false;
		float caretX = 0;
		float anchorX = 0;
		GlyphLookup lookup{ font };
		auto advance = [&](std::string_view source, std::size_t& pos)
		{
			const Glyph* glyph = lookup(decodeUtf8(source, pos));
			return glyph ? lookup.advance(*glyph, source, pos) : 0.0f;
		};
		if (focusedId() == fieldId)
		{
			if (edit.owner != fieldId)
			{
				edit = {};
				edit.owner = fieldId;
				edit.caret = edit.anchor = value.size();
				edit.blink = impl->lastFrameTime;
			}
			edit.seen = true;
			setWantCaptureKeyboard(true);
			auto boundary = [&](std::size_t pos)
			{
				pos = std::min(pos, value.size());
				while (pos && pos < value.size() && (value[pos] & 0xC0) == 0x80)
					--pos;
				return pos;
			};
			edit.caret = boundary(edit.caret);
			edit.anchor = boundary(edit.anchor);
			edit.first = boundary(edit.first);
			const auto oldCaret = edit.caret;
			if (activeId() == fieldId)
			{
				impl->activeIdSeen = true;
				setWantCaptureMouse(true);
				setMouseCursor(Cursor::text);
				float x = inner.x;
				edit.caret = edit.first;
				if (mousePosition().x < x && edit.first)
					edit.caret = boundary(edit.first - 1);
				else
				{
					while (edit.caret < value.size() && x <= inner.right())
					{
						auto next = edit.caret;
						const float width = advance(value, next);
						if (mousePosition().x < x + width * 0.5f)
							break;
						x += width;
						edit.caret = next;
					}
				}
				if (pressed && !shift)
					edit.anchor = edit.caret;
				if (mouseButtonReleased(MouseButton::left) || !mouseButtonDown(MouseButton::left))
					releaseMouseCapture(fieldId);
			}
			auto repeat = [&](Key k)
			{
				const float held = keyDownDuration(k) - 0.4f;
				return keyPressed(k) || (held >= 0 && std::floor(held * 25) >
					std::floor((held - impl->frameDelta) * 25));
			};
			auto move = [&](std::size_t pos)
			{
				edit.caret = pos;
				if (!shift)
					edit.anchor = pos;
			};
			auto previous = [&] { return edit.caret ? boundary(edit.caret - 1) : 0; };
			auto next = [&]
			{
				auto pos = edit.caret;
				if (pos < value.size())
					decodeUtf8(value, pos);
				return pos;
			};
			if (ctrl && keyPressed(Key::a))
			{
				edit.anchor = 0;
				edit.caret = value.size();
			}
			else if (keyPressed(Key::home))
				move(0);
			else if (keyPressed(Key::end))
				move(value.size());
			else if (repeat(Key::left))
				move(!shift && edit.anchor != edit.caret ? std::min(edit.anchor, edit.caret) : previous());
			else if (repeat(Key::right))
				move(!shift && edit.anchor != edit.caret ? std::max(edit.anchor, edit.caret) : next());

			auto replace = [&](std::string_view input)
			{
				const auto start = std::min(edit.caret, edit.anchor);
				const auto length = std::max(edit.caret, edit.anchor) - start;
				if (hexField)
				{
					if (input.size() + value.size() - length > 7)
						return;
					char candidate[7];
					auto end = std::copy_n(value.begin(), start, candidate);
					end = std::copy(input.begin(), input.end(), end);
					end = std::copy(value.begin() + start + length, value.end(), end);
					const auto first = candidate + (end != candidate && *candidate == '#');
					if (end - first > 6 || std::string_view(first, end - first).find_first_not_of("0123456789abcdefABCDEF") != std::string_view::npos)
						return;
				}
				if (number && !number->accept(value, start, length, input))
					return;
				if (std::string_view(value).substr(start, length) != input)
				{
					value.replace(start, length, input);
					changed = true;
				}
				edit.caret = edit.anchor = start + input.size();
			};
			if (ctrl && (keyPressed(Key::c) || keyPressed(Key::x)))
			{
				const auto start = std::min(edit.caret, edit.anchor);
				const auto length = std::max(edit.caret, edit.anchor) - start;
				if (length && impl->writeClipboard && impl->writeClipboard(std::string_view(value).substr(start, length))
					&& keyPressed(Key::x))
					replace({});
			}
			else if (repeat(Key::backspace) || repeat(Key::deleteKey))
			{
				if (edit.anchor == edit.caret)
					edit.anchor = repeat(Key::backspace) ? previous() : next();
				replace({});
			}
			else if ((ctrl && keyPressed(Key::v) && impl->readClipboard) || (!ctrl && !textInput().empty()))
			{
				std::string paste;
				if (ctrl)
					paste = impl->readClipboard();
				const std::string_view input = ctrl ? std::string_view(paste) : textInput();
				const auto control = [](unsigned char ch) { return ch < 32 || ch == 127; };
				if (!number && !hexField && std::any_of(input.begin(), input.end(), control))
				{
					if (!ctrl)
						paste.assign(input);
					std::erase_if(paste, control);
					if (!paste.empty())
						replace(paste);
				}
				else if (!input.empty())
					replace(input);
			}

			if (number)
			{
				const int direction = int(repeat(Key::up)) - int(repeat(Key::down));
				if (keyPressed(Key::escape))
					number->value = impl->originalNumber;
				else if (direction)
					number->value = std::clamp(number->value + direction * number->step,
						number->minimum, number->maximum);
				if (direction || keyPressed(Key::escape) || keyPressed(Key::enter) || keyPressed(Key::tab))
				{
					number->format(value);
					edit.anchor = edit.caret = value.size();
				}
			}

			if (changed || pressed || edit.caret != oldCaret)
				edit.blink = impl->lastFrameTime;
			edit.first = std::min(boundary(edit.first), edit.caret);
			auto start = edit.caret;
			while (start > 0 && (start > edit.first || edit.caret == value.size()))
			{
				const auto prev = boundary(start - 1);
				auto pos = prev;
				const float width = advance(value, pos);
				if (caretX + width > inner.width - 2)
					break;
				caretX += width;
				start = prev;
			}
			edit.first = start;
			if (keyPressed(Key::enter) || keyPressed(Key::escape) || keyPressed(Key::tab))
			{
				releaseKeyboardCapture(fieldId);
				releaseMouseCapture(fieldId);
			}
		}

		const bool focused = focusedId() == fieldId;
		const auto fieldMotion = interaction(fieldId, hovered && !focused, focused);
		if (theme.glassInputs)
			glassField(field, fieldMotion.hover, fieldMotion.press, theme);
		else
		{
			const float rounding = std::min(4.0f, theme.rounding.frame);
			fillRect(field, mix(colors.border, colors.accent, fieldMotion.press), rounding);
			fillRect({ field.x + 1, field.y + 1, field.width - 2, height - 2 },
				mix(colors.button, colors.buttonHovered, fieldMotion.hover), std::max(0.0f, rounding - 1));
		}
		const Vec2 pos{ inner.x, field.y + (height - font.lineHeight) * 0.5f };
		const auto source = value.empty() ? placeholder : std::string_view(value);
		const std::size_t first = focused ? edit.first : 0;
		std::size_t end = first;
		float visibleWidth = 0;
		while (end < source.size() && visibleWidth < inner.width)
		{
			visibleWidth += advance(source, end);
			if (focused && end <= edit.anchor)
				anchorX = visibleWidth;
		}
		pushClipRect(inner);
		if (focused && edit.anchor != edit.caret)
		{
			Color selection = colors.accent;
			selection.a *= 0.5f;
			fillRect({ pos.x + std::min(anchorX, caretX), pos.y, std::abs(caretX - anchorX), font.lineHeight }, selection);
		}
		text(pos, source.substr(first, end - first), font, impl->activeFont->texture,
			value.empty() ? colors.textDisabled : colors.text);
		if (focused && std::chrono::duration_cast<std::chrono::milliseconds>(impl->lastFrameTime - edit.blink).count() % 1000 < 550)
			fillRect({ pos.x + caretX, pos.y, 1, font.lineHeight }, colors.text);
		popClipRect();
		return changed;
	}

	Vec2 Context::measureText(std::string_view text, const Font& font) const noexcept
	{
		if (text.empty())
			return {};

		float width = 0.0f;
		float lineWidth = 0.0f;
		float height = font.lineHeight;
		GlyphLookup lookup{ font };
		for (std::size_t i = 0; i < text.size();)
		{
			const std::uint32_t codepoint = decodeUtf8(text, i);
			if (codepoint == '\n')
			{
				width = std::max(width, lineWidth);
				lineWidth = 0.0f;
				height += font.lineHeight;
				continue;
			}

			const Glyph* glyph = lookup(codepoint);
			if (glyph)
				lineWidth += lookup.advance(*glyph, text, i);
		}

		return { std::max(width, lineWidth), height };
	}

	void Context::pushLayer(Layer layer)
	{
		impl->layerStack.push_back(layer);
		const std::size_t depth = impl->layerStack.size();
		if (impl->clipStacks.size() <= depth)
			impl->clipStacks.resize(depth + 1);
		impl->clipStacks[depth].clear();
		impl->clipStacks[depth].push_back({ 0.0f, 0.0f, impl->displaySize.x, impl->displaySize.y });
		if (impl->zStacks.size() <= depth)
			impl->zStacks.resize(depth + 1);
		impl->zStacks[depth].clear();
	}

	void Context::popLayer()
	{
		if (impl->layerStack.empty())
			return;
		impl->layerStack.pop_back();
	}

	void Context::pushZ(int z)
	{
		impl->currentZStack().push_back(z);
	}

	void Context::popZ()
	{
		std::vector<int>& stack = impl->currentZStack();
		if (!stack.empty())
			stack.pop_back();
	}

	void Context::pushClipRect(Rect rect)
	{
		impl->currentClipStack().push_back(impl->toPixels(rect).intersect(impl->currentClip()));
	}

	void Context::popClipRect()
	{
		std::vector<Rect>& stack = impl->currentClipStack();
		if (!stack.empty())
			stack.pop_back();
	}

	void Context::setDisplaySize(Vec2 size) noexcept
	{
		impl->displaySize = size;
		impl->data.displaySize = size;
	}

	Vec2 Context::cursorPosition() const noexcept
	{
		return impl->cursorPosition;
	}

	void Context::setCursorPosition(Vec2 position) noexcept
	{
		impl->cursorPosition = position;
	}

	Rect Context::contentRegion() const noexcept
	{
		return impl->contentRegion;
	}

	void Context::setContentRegion(Rect region) noexcept
	{
		impl->contentRegion = region;
		if (!impl->layoutStack.empty())
		{
			Impl::LayoutState& layout = impl->layoutStack.back();
			layout.origin = { region.x, region.y };
			layout.extent = {};
			layout.previousItemPosition = {};
			layout.previousItemSize = {};
			layout.lineTop = region.y;
			layout.lineHeight = 0.0f;
			layout.hasItem = false;
		}
		impl->cursorPosition = { region.x, region.y };
	}

	Vec2 Context::contentRegionAvail() const noexcept
	{
		const Rect& region = impl->contentRegion;
		return {
			std::max(0.0f, region.right() - std::max(impl->cursorPosition.x, region.x)),
			std::max(0.0f, region.bottom() - std::max(impl->cursorPosition.y + impl->activeScrollY(), region.y))
		};
	}

	void Context::pushPadding(Vec2 padding)
	{
		const Vec2 amount{ std::max(0.0f, padding.x), std::max(0.0f, padding.y) };
		const Vec2 origin = impl->cursorPosition + amount;
		impl->layoutStack.push_back(impl->makeLayout(
			Impl::LayoutDirection::vertical,
			origin,
			amount,
			impl->contentRegion,
			true));
		impl->padding += amount;
		impl->contentRegion.x += amount.x;
		impl->contentRegion.y += amount.y;
		impl->contentRegion.width = std::max(0.0f, impl->contentRegion.width - amount.x * 2.0f);
		impl->contentRegion.height = std::max(0.0f, impl->contentRegion.height - amount.y * 2.0f);
		impl->cursorPosition = origin;
	}

	void Context::popPadding()
	{
		if (impl->layoutStack.size() <= 1)
			return;

		const Impl::LayoutState state = impl->layoutStack.back();
		if (!state.paddingLayout || state.windowLayout || state.childLayout || state.groupLayout ||
			state.columnLayout)
			return;

		impl->layoutStack.pop_back();
		impl->padding -= state.padding;
		impl->contentRegion = state.contentRegion;
		impl->cursorPosition = state.origin - state.padding;
		const Vec2 extent = state.extent + state.padding * 2.0f;
		if (extent.x > 0.0f || extent.y > 0.0f)
			advanceCursor(extent);
	}

	Vec2 Context::padding() const noexcept
	{
		return impl->padding;
	}

	Vec2 Context::itemSpacing() const noexcept
	{
		return impl->theme.spacing.itemSpacing;
	}

	void Context::setItemSpacing(Vec2 spacing) noexcept
	{
		impl->theme.spacing.itemSpacing = spacing;
	}

	void Context::advanceCursor(Vec2 itemSize) noexcept
	{
		if (impl->layoutStack.empty())
			return;

		Impl::LayoutState& layout = impl->layoutStack.back();
		const Vec2 itemPosition = impl->cursorPosition;
		layout.extent.x = std::max(layout.extent.x, itemPosition.x + itemSize.x - layout.origin.x);
		layout.extent.y = std::max(layout.extent.y, itemPosition.y + itemSize.y - layout.origin.y);
		layout.previousItemPosition = itemPosition;
		layout.previousItemSize = itemSize;
		layout.hasItem = true;
		if (layout.direction == Impl::LayoutDirection::vertical)
		{
			if (itemPosition.y != layout.lineTop)
			{
				layout.lineTop = itemPosition.y;
				layout.lineHeight = 0.0f;
			}
			layout.lineHeight = std::max(layout.lineHeight, itemSize.y);
			impl->cursorPosition = {
				layout.origin.x,
				layout.lineTop + layout.lineHeight + impl->theme.spacing.itemSpacing.y
			};
		}
		else
		{
			layout.lineTop = layout.origin.y;
			layout.lineHeight = std::max(layout.lineHeight, itemSize.y);
			impl->cursorPosition = {
				itemPosition.x + itemSize.x + impl->theme.spacing.itemSpacing.x,
				layout.origin.y
			};
		}
	}

	Context::RowRange Context::visibleRows(int count, float height, float step) const noexcept
	{
		if (impl->activeId || impl->focusedId || step <= 0)
			return { 0, count };
		const Rect clip = impl->currentClip();
		if (clip.width <= 0 || clip.height <= 0)
			return { 0, 0 };
		const float margin = std::max(2.0f / impl->scale, impl->theme.glow.radius);
		const double y = impl->cursorPosition.y;
		const double first = (clip.y / impl->scale - margin - y - height) / step;
		const double end = (clip.bottom() / impl->scale + margin - y) / step;
		return { static_cast<int>(std::clamp(std::floor(first) + 1, 0.0, double(count))),
			static_cast<int>(std::clamp(std::ceil(end), 0.0, double(count))) };
	}

	void Context::beginVertical()
	{
		impl->layoutStack.push_back(impl->makeLayout(Impl::LayoutDirection::vertical, impl->cursorPosition));
	}

	void Context::finishVerticalLayout()
	{
		const Impl::LayoutState state = impl->layoutStack.back();
		impl->layoutStack.pop_back();
		impl->cursorPosition = state.origin;
		if (state.extent.x > 0.0f || state.extent.y > 0.0f)
			advanceCursor(state.extent);
	}

	void Context::endVertical()
	{
		if (impl->layoutStack.size() <= 1)
			return;

		const Impl::LayoutState state = impl->layoutStack.back();
		if (state.paddingLayout || state.windowLayout || state.childLayout || state.groupLayout ||
			state.columnLayout || state.direction != Impl::LayoutDirection::vertical)
			return;

		finishVerticalLayout();
	}

	void Context::beginHorizontal()
	{
		impl->layoutStack.push_back(impl->makeLayout(Impl::LayoutDirection::horizontal, impl->cursorPosition));
	}

	void Context::endHorizontal()
	{
		if (impl->layoutStack.size() <= 1)
			return;

		const Impl::LayoutState state = impl->layoutStack.back();
		if (state.paddingLayout || state.windowLayout || state.childLayout || state.groupLayout ||
			state.columnLayout || state.direction != Impl::LayoutDirection::horizontal)
			return;

		impl->layoutStack.pop_back();
		impl->cursorPosition = state.origin;
		if (state.extent.x > 0.0f || state.extent.y > 0.0f)
			advanceCursor(state.extent);
	}

	void Context::sameLine(float spacing) noexcept
	{
		if (impl->layoutStack.empty())
			return;

		Impl::LayoutState& layout = impl->layoutStack.back();
		if (!layout.hasItem)
			return;

		if (layout.direction == Impl::LayoutDirection::vertical)
		{
			const float gap = spacing < 0.0f ? impl->theme.spacing.itemSpacing.x : spacing;
			impl->cursorPosition = {
				layout.previousItemPosition.x + layout.previousItemSize.x + gap,
				layout.lineTop
			};
		}
		else
		{
			if (spacing < 0.0f)
				return;
			impl->cursorPosition.x = layout.previousItemPosition.x + layout.previousItemSize.x + spacing;
		}
	}

	void Context::separator(std::string_view label)
	{
		const auto& colors = impl->theme.colors;
		const Vec2 origin = impl->cursorPosition;
		const float thickness = 1.0f / impl->scale;
		if (label.empty() && !impl->layoutStack.empty() &&
			impl->layoutStack.back().direction == Impl::LayoutDirection::horizontal)
		{
			const float height = std::max({ thickness, lineHeight(), impl->layoutStack.back().lineHeight });
			fillRect({ origin.x, origin.y, thickness, height }, colors.border);
			advanceCursor({ thickness, height });
			return;
		}

		const float width = contentRegionAvail().x;
		const float height = label.empty() ? thickness : std::max(thickness, lineHeight());
		advanceCursor({ width, height });
		float offset = 0;
		if (!label.empty())
		{
			const Rect bounds{ origin.x, origin.y, width, height };
			if (!Impl::visible(impl->toPixels(bounds), impl->currentClip()))
				return;
			const float textWidth = measureText(label).x;
			if (textWidth > width)
				pushClipRect(bounds);
			text(origin, label, impl->activeFont->font, impl->activeFont->texture, colors.textDisabled);
			if (textWidth > width)
				popClipRect();
			offset = textWidth + impl->theme.spacing.itemSpacing.x;
		}
		if (width > offset)
			fillRect({ origin.x + offset, origin.y + (height - thickness) * 0.5f, width - offset, thickness }, colors.border);
	}

	void Context::progressBar(float fraction, Vec2 size)
	{
		progressBar({}, fraction, size);
	}

	void Context::progressBar(std::string_view label, float fraction, Vec2 size)
	{
		const float available = contentRegionAvail().x;
		const float width = size.x > 0 ? std::min(size.x, available) : available;
		const float height = size.y > 0 ? size.y : std::max(1.0f, impl->theme.sizing.progressHeight);
		const float header = label.empty() ? 0.0f : lineHeight() + impl->theme.spacing.itemSpacing.y;
		impl->alignCursorX(width);
		const Vec2 origin = impl->cursorPosition;
		const Rect bounds{ origin.x, origin.y, width, header + height };
		advanceCursor({ width, bounds.height });
		const Rect clip = impl->currentClip();
		if (width <= 0 || clip.width <= 0 || clip.height <= 0 || !Impl::visible(impl->toPixels(bounds), clip))
			return;

		const float ratio = std::isnan(fraction) ? 0.0f : std::clamp(fraction, 0.0f, 1.0f);
		const auto& colors = impl->theme.colors;
		if (!label.empty())
		{
			char buffer[4];
			auto end = std::to_chars(buffer, buffer + 3, std::lround(ratio * 100)).ptr;
			*end++ = '%';
			const std::string_view percent(buffer, end - buffer);
			const float valueWidth = std::min(width, measureText(percent).x);
			const float labelWidth = width - valueWidth - impl->theme.spacing.itemSpacing.x;
			fieldText({ origin.x, origin.y, labelWidth, lineHeight() }, label, colors.text);
			fieldText({ bounds.right() - valueWidth, origin.y, valueWidth, lineHeight() },
				percent, colors.textDisabled);
		}

		const Rect track{ origin.x, origin.y + header, width, height };
		const float rounding = std::min(width, height) * 0.5f;
		if (ratio > 0)
			accentGlow({ track.x, track.y, width * ratio, height }, 0.7f * std::min(1.0f, width * ratio / height));
		if (ratio < 1)
			fillRect(track, colors.border, rounding);
		if (ratio > 0)
		{
			const float filled = width * ratio;
			fillRect({ track.x, track.y, filled, height }, colors.accent, std::min(rounding, filled * 0.5f));
		}
	}

	void Context::spacing() noexcept
	{
		advanceCursor({});
	}

	void Context::dummy(Vec2 size) noexcept
	{
		advanceCursor(size);
	}

	bool Context::beginWindow(std::string_view title, Rect initialRect)
	{
		return beginWindowImpl(title, initialRect, nullptr);
	}

	bool Context::beginTitlelessWindow(std::string_view key, Rect rect, Vec2 dragSize)
	{
		return beginWindowImpl(key, rect, &dragSize);
	}

	bool Context::beginWindowImpl(std::string_view title, Rect initialRect, const Vec2* dragSize)
	{
		if (impl->activeFont->font.glyphs.empty())
			return false;

		const Id windowId = id(title);
		const auto it = impl->windowIndices.find(windowId);
		const bool isNew = it == impl->windowIndices.end();
		const auto index = isNew ? impl->windows.size() : it->second;
		Rect rect = isNew ? initialRect : impl->windows[index].rect;
		if (rect.width <= 0.0f || rect.height <= 0.0f)
			return false;

		const auto& titleFace = impl->widgetFont(FontRole::heading);
		const Font& font = titleFace.font;
		const Theme& theme = impl->theme;
		const float titleBarHeight = dragSize ? 0.0f : font.lineHeight + theme.spacing.framePadding.y * 2.0f;
		const float dragWidth = dragSize ? std::clamp(dragSize->x, 0.0f, rect.width) : rect.width;
		const float dragHeight = dragSize ? std::clamp(dragSize->y, 0.0f, rect.height) : titleBarHeight;
		const float minWidth = 120.0f;
		const float minHeight = titleBarHeight + theme.spacing.windowPadding.y * 2.0f + 30.0f;
		const Id dragId = hashBytes(windowId, &kWindowDragTag, sizeof(kWindowDragTag));
		const Id resizeId = hashBytes(windowId, &kWindowResizeTag, sizeof(kWindowResizeTag));
		const Vec2 mouse = mousePosition();
		const Vec2 display{
			impl->displaySize.x / impl->scale,
			impl->displaySize.y / impl->scale
		};

		if (impl->activeId == dragId)
		{
			if (!mouseButtonDown(MouseButton::left))
			{
				releaseMouseCapture(dragId);
			}
			else
			{
				impl->activeIdSeen = true;
				rect.x = mouse.x - impl->windowDragOffset.x;
				rect.y = mouse.y - impl->windowDragOffset.y;
				const float minX = std::min(32.0f, dragWidth) - dragWidth;
				const float maxX = display.x - 32.0f;
				rect.x = maxX >= minX ? std::clamp(rect.x, minX, maxX) : minX;
				const float maxY = display.y - dragHeight;
				rect.y = maxY >= 0.0f ? std::clamp(rect.y, 0.0f, maxY) : 0.0f;
			}
		}
		else if (impl->activeId == resizeId)
		{
			if (!mouseButtonDown(MouseButton::left))
			{
				releaseMouseCapture(resizeId);
			}
			else
			{
				impl->activeIdSeen = true;
				rect.width = std::max(minWidth, mouse.x - impl->windowResizeOffset.x - rect.x);
				rect.height = std::max(minHeight, mouse.y - impl->windowResizeOffset.y - rect.y);
			}
		}

		const Impl::Surface windowSurface{ Impl::SurfaceKind::window, windowId };
		const Rect dragArea{ rect.x, rect.y, dragWidth, dragHeight };
		const Rect gripRect{ rect.right() - 12.0f, rect.bottom() - 12.0f, 12.0f, 12.0f };
		const bool gripHovered = impl->hitTestSurface(gripRect, windowSurface);
		if (impl->activeId == resizeId || gripHovered)
			setMouseCursor(Cursor::resizeDiagonal);

		if (impl->activeId == 0 && mouseButtonPressed(MouseButton::left) && impl->pressedWindow == windowId)
		{
			if (impl->hitTestSurface(dragArea, windowSurface))
			{
				captureMouse(dragId);
				impl->windowDragOffset = mouse - Vec2{ rect.x, rect.y };
			}
			else if (gripHovered)
			{
				captureMouse(resizeId);
				impl->windowResizeOffset = mouse - Vec2{ rect.right(), rect.bottom() };
			}
		}

		const Impl::WindowState window{ windowId, rect, impl->frameIndex };
		if (isNew)
		{
			impl->windows.push_back(window);
			impl->windowIndices.emplace(windowId, index);
		}
		else
			impl->windows[index] = window;
		const Impl::SavedState savedState = impl->saveState();
		pushZ(static_cast<int>(index));

		shadow(rect, theme.colors.windowShadow, theme.shadows.window, { 0, theme.shadows.window * 0.25f });
		fillRect(rect, theme.colors.window, theme.rounding.window);
		if (!dragSize)
			fillRect(dragArea, theme.colors.child);
		strokeRect(rect, theme.colors.border, 1.0f, theme.rounding.window);
		if (!dragSize)
			text({ rect.x + theme.spacing.framePadding.x, rect.y + theme.spacing.framePadding.y },
				title, font, titleFace.texture, theme.colors.text);
		const float gripX = rect.right() - 12.0f;
		const float gripY = rect.bottom() - 12.0f;
		line({ gripX + 4.0f, gripY + 10.0f }, { gripX + 10.0f, gripY + 4.0f },
			theme.colors.textDisabled, 1.0f);
		line({ gripX + 7.0f, gripY + 10.0f }, { gripX + 10.0f, gripY + 7.0f },
			theme.colors.textDisabled, 1.0f);

		const bool hovered = impl->hitTestSurface(rect, windowSurface);
		if (hovered)
			setWantCaptureMouse(true);

		const Rect content{
			rect.x + theme.spacing.windowPadding.x,
			rect.y + titleBarHeight + theme.spacing.windowPadding.y,
			std::max(0.0f, rect.width - theme.spacing.windowPadding.x * 2.0f),
			std::max(0.0f, rect.height - titleBarHeight - theme.spacing.windowPadding.y * 2.0f)
		};
		const float scrollY = std::max(0.0f, impl->scrollYFor(windowId));
		const Vec2 contentOrigin{ content.x, content.y - scrollY };

		impl->containerStack.push_back({
			Impl::ContainerKind::window,
			savedState,
			rect,
			content,
			windowId,
			scrollY,
			hovered
		});
		impl->contentRegion = content;
		impl->padding = {};
		impl->cursorPosition = contentOrigin;
		pushClipRect(content);
		impl->idStack.push_back(windowId);
		impl->layoutStack.push_back(impl->makeLayout(
			Impl::LayoutDirection::vertical,
			contentOrigin,
			{},
			content,
			false,
			true));
		return true;
	}

	void Context::endWindow()
	{
		std::size_t index = impl->containerStack.size();
		while (index > 0 && impl->containerStack[index - 1].kind != Impl::ContainerKind::window)
			--index;
		if (index == 0)
			return;

		const Impl::ContainerState state = impl->containerStack[index - 1];
		const std::size_t rootIndex = state.saved.layoutStackSize;
		const float contentHeight = rootIndex < impl->layoutStack.size()
			? impl->layoutStack[rootIndex].extent.y
			: 0.0f;
		const float maxScroll = std::max(0.0f, contentHeight - state.contentRect.height);
		float scrollY = std::clamp(state.scrollY, 0.0f, maxScroll);
		if (impl->mouseWheelDelta != 0.0f && state.hovered && maxScroll > 0.0f && !impl->wheelConsumed)
		{
			scrollY = std::clamp(
				scrollY - impl->mouseWheelDelta * 3.0f * lineHeight(),
				0.0f,
				maxScroll);
			impl->wheelConsumed = true;
		}
		impl->scrollOffsets[state.scrollId] = scrollY;
		impl->containerStack.resize(index - 1);
		impl->restoreState(state.saved);
		if (maxScroll <= 0.0f)
			return;
		pushZ(static_cast<int>(impl->windowIndices.at(state.scrollId)));
		drawScrollIndicator(*this, state.contentRect, contentHeight, scrollY, maxScroll, impl->theme);
		popZ();
	}

	bool Context::isWindowFocused() const noexcept
	{
		for (auto it = impl->containerStack.rbegin(); it != impl->containerStack.rend(); ++it)
		{
			if (it->kind == Impl::ContainerKind::window)
				return it->scrollId == impl->focusedWindow;
		}
		return false;
	}

	namespace
	{
		std::string_view bindingName(const KeyBinding& binding, char (&buffer)[64])
		{
			static constexpr std::string_view names[] = {
				"a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l", "m",
				"n", "o", "p", "q", "r", "s", "t", "u", "v", "w", "x", "y", "z",
				"0", "1", "2", "3", "4", "5", "6", "7", "8", "9",
				"f1", "f2", "f3", "f4", "f5", "f6", "f7", "f8", "f9", "f10", "f11", "f12",
				"esc", "tab", "caps lock", "space", "enter", "backspace",
				"insert", "delete", "home", "end", "page up", "page down",
				"up", "down", "left", "right", "lshift", "rshift", "lctrl", "rctrl", "lalt", "ralt", "lwin", "rwin",
				"-", "=", "[", "]", "\\", ";", "'", "`", ",", ".", "/",
				"print screen", "scroll lock", "pause", "menu", "num lock",
				"num 0", "num 1", "num 2", "num 3", "num 4", "num 5", "num 6", "num 7", "num 8", "num 9",
				"num *", "num +", "num -", "num .", "num /"
			};
			static_assert(std::size(names) == static_cast<std::size_t>(Key::none));
			if (binding.key >= Key::none)
				return "unbound";
			char* end = buffer;
			auto append = [&](std::string_view part) { end = std::copy(part.begin(), part.end(), end); };
			if ((binding.mods & KeyMods::ctrl) != KeyMods::none)
				append("ctrl+");
			if ((binding.mods & KeyMods::shift) != KeyMods::none)
				append("shift+");
			if ((binding.mods & KeyMods::alt) != KeyMods::none)
				append("alt+");
			if ((binding.mods & KeyMods::super) != KeyMods::none)
				append("win+");
			append(names[static_cast<std::size_t>(binding.key)]);
			return { buffer, static_cast<std::size_t>(end - buffer) };
		}
	}

	bool Context::bindingActive(const KeyBinding& binding) const noexcept
	{
		if (!binding.enabled || binding.key >= Key::none || isKeyboardCaptured() ||
			wantCaptureKeyboard() || !impl->popups.empty() || keyMods() != binding.mods)
			return false;
		return binding.mode == BindMode::hold ? keyDown(binding.key) : keyPressed(binding.key);
	}

	bool Context::keyBind(std::string_view label, KeyBinding& binding)
	{
		const auto& colors = impl->theme.colors;
		const Vec2 origin = impl->cursorPosition;
		const float height = std::max(impl->theme.sizing.fieldHeight, lineHeight() + 10);
		const Rect row{ origin.x, origin.y, contentRegionAvail().x, height };
		advanceCursor({ row.width, height });
		const Rect clip = impl->currentClip();
		const bool visible = row.width >= 32 && clip.width > 0 && clip.height > 0 &&
			Impl::visible(impl->toPixels(row), clip);
		if (!visible && !activeId())
			return false;
		const KeyBinding before = binding;
		char buffer[64];
		const auto name = bindingName(binding, buffer);
		const float width = std::min(row.width, std::max(impl->theme.sizing.controlWidth, measureText(name).x + 42));
		const Rect field{ row.right() - width, row.y, width, height };
		const auto state = buttonBehavior(visible ? field : Rect{}, label);
		if (!visible)
			return false;
		fieldText({ row.x, row.y, row.width - width - 8, height }, label, colors.text);
		const bool rightClick = mouseButtonPressed(MouseButton::right) && !activeId() && hitTest(row);
		const bool opening = state.clicked || rightClick;
		const Id menu = opening || !impl->popups.empty() ? hashBytes(state.id, "binding", 7) : 0;
		if (opening)
		{
			setFocusedId(0);
			setWantCaptureMouse(true);
			openPopup(menu);
		}
		auto popup = std::find_if(impl->popups.begin(), impl->popups.end(),
			[menu](const auto& entry) { return entry.id == menu; });
		const bool open = popup != impl->popups.end();
		if (impl->theme.glassInputs)
		{
			const auto t = interaction(state.id, state.hovered, state.held);
			glassField(field, t.hover, open ? 1.0f : t.press, impl->theme);
		}
		else
			fillRect(field, buttonColor(state, colors), 5);
		fieldText({ field.x + 9, field.y, width - 36, height }, name,
			binding.enabled && binding.key != Key::none ? colors.text : colors.textDisabled);
		for (int i = 0; i < 3; ++i)
			fillCircle({ field.right() - 20 + i * 5, field.y + height * 0.5f }, 1.4f, colors.textDisabled);

		if (!open)
			return false;

		const Vec2 display = impl->displaySize / impl->scale;
		const float panelWidth = std::min(242.0f, display.x);
		const float pitch = height + 6;
		const float menuHeight = pitch * 5 + 14;
		const float side = display.x >= panelWidth + 174 ? 164.0f : 0.0f;
		if (opening)
		{
			popup->recording = state.clicked;
			if (state.clicked)
				popup->openPosition = { field.right() - panelWidth - side, field.bottom() + 4 };
		}
		if (!beginPopup(menu, { side + panelWidth, menuHeight }, { 8, 8 }))
			return false;
		setWantCaptureKeyboard(true);
		const Rect content = contentRegion();
		const float left = content.x + side;
		const float available = content.width - side;
		const auto& icons = impl->theme.icons;
		auto caption = [&](Rect area, std::string_view text, Color tint, std::uint32_t icon)
		{
			float pad = 8;
			if (icon && impl->iconTexture.id)
			{
				const auto* glyph = findGlyph(impl->iconFont, icon);
				if (glyph && glyph->size.x > 0 && glyph->size.y > 0)
				{
					drawIcon({ area.x + pad, area.y + height * 0.5f - 7, 14, 14 }, *glyph, tint);
					pad += 23;
				}
			}
			fieldText({ area.x + pad, area.y, area.width - pad - 4, area.height }, text, tint);
		};
		auto entry = [&](Rect area, std::string_view text, Color tint, std::uint32_t icon)
		{
			const auto item = buttonBehavior(area, text);
			const auto t = interaction(item.id, item.hovered, item.held);
			drawHighlight(area, t, 5);
			caption(area, text, tint, icon);
			return item.clicked;
		};
		if (side > 0)
		{
			fillRect({ left - 5, content.y, 1, content.height }, colors.border);
			const Rect title{ content.x, content.y, side - 11, height };
			fillRect(title, colors.buttonHovered, 6);
			fieldText({ title.x + 8, title.y, title.width - 30, height }, label, colors.text);
			const Vec2 tip{ title.right() - 9, title.y + height * 0.5f };
			line({ tip.x - 4, tip.y - 4 }, tip, colors.text, 1.5f);
			line(tip, { tip.x - 4, tip.y + 4 }, colors.text, 1.5f);
			if (entry({ title.x, title.y + pitch, title.width, height }, "record key", colors.text, icons.keyboard))
				popup->recording = true;
			if (entry({ title.x, title.y + pitch * 2, title.width, height }, "copy shortcut", binding.key == Key::none ? colors.textDisabled : colors.text, icons.copy)
				&& impl->writeClipboard && binding.key != Key::none)
				impl->writeClipboard(name);
			if (entry({ title.x, title.y + pitch * 4, title.width, height }, "reset mode", colors.text, icons.reset))
			{
				binding.mode = BindMode::toggle;
				binding.enabled = true;
				popup->recording = false;
			}
		}

		const Rect keyArea{ left, content.y, available, height };
		if (buttonBehavior(keyArea, "key").clicked)
			popup->recording = true;
		if (popup->recording)
		{
			for (int i = 0; i < static_cast<int>(Key::none); ++i)
			{
				const auto key = static_cast<Key>(i);
				if (!keyPressed(key) || key == Key::escape || (key >= Key::leftShift && key <= Key::rightSuper))
					continue;
				binding.key = key;
				binding.mods = keyMods();
				binding.enabled = true;
				popup->recording = false;
				break;
			}
		}

		const auto shortcut = popup->recording ? std::string_view("press a key") : bindingName(binding, buffer);
		const float capWidth = std::clamp(measureText(shortcut).x + 16, 50.0f, std::max(50.0f, available - 64));
		const Rect cap{ keyArea.right() - capWidth, keyArea.y, capWidth, height };
		caption({ left, keyArea.y, available - capWidth, height }, "key", colors.text, icons.keyboard);
		if (impl->theme.glassInputs)
			glassField(cap, hitTest(cap) ? 1.0f : 0.0f, popup->recording ? 1.0f : 0.0f, impl->theme);
		else
			fillRect(cap, popup->recording ? colors.accent : colors.button, 5);
		fieldText({ cap.x + 8, cap.y, cap.width - 16, height }, shortcut, colors.text);

		const Rect mode{ left, content.y + pitch, available, height };
		const float segment = std::min(62.0f, available * 0.32f);
		caption({ mode.x, mode.y, available - 2 * segment, height }, "mode", colors.text, icons.mode);
		const float start = mode.right() - segment * 2;
		if (buttonBehavior({ start, mode.y, segment, height }, "toggle").clicked)
			binding.mode = BindMode::toggle;
		if (buttonBehavior({ start + segment, mode.y, segment, height }, "hold").clicked)
			binding.mode = BindMode::hold;
		fillRect({ start, mode.y, segment * 2, height }, colors.button, 5);
		for (int i = 0; i < 2; ++i)
		{
			const bool selected = (i == 0) == (binding.mode == BindMode::toggle);
			const auto text = i == 0 ? std::string_view("toggle") : std::string_view("hold");
			const float x = start + i * segment;
			if (selected)
				fillRect({ x, mode.y, segment, height }, colors.buttonHovered, 5);
			fieldText({ x + (segment - measureText(text).x) * 0.5f, mode.y, segment, height },
				text, selected ? colors.accent : colors.textDisabled);
		}
		const Rect enabled{ left, content.y + pitch * 2, available, height };
		const auto interaction = buttonBehavior(enabled, "enabled");
		if (interaction.clicked)
			binding.enabled = !binding.enabled;
		caption({ left, enabled.y, available - 42, height }, "enabled", colors.text, icons.power);
		drawBoolean({ enabled.right() - 34, enabled.y + height * 0.5f - 9, 32, 18 }, binding.enabled, true, interaction);
		fieldText({ left + 6, content.y + pitch * 3, available - 10, height },
			binding.mode == BindMode::hold ? "on while held" : "switch on each press", colors.textDisabled);
		fillRect({ left, content.y + pitch * 4 - 3, available, 1 }, colors.border);
		if (entry({ left, content.y + pitch * 4, available, height }, "delete binding", colors.danger, icons.remove))
		{
			binding = {};
			closeCurrentPopup();
		}
		endPopup();
		return binding != before;
	}

	void Context::tooltip(std::string_view title, std::string_view description, std::uint32_t icon, float delay)
	{
		const Rect target = impl->lastItem();
		if (impl->activeFont->font.glyphs.empty() || title.empty() || activeId() || mouseButtonDown(MouseButton::right) ||
			impl->popups.size() != impl->popupFrames.size() || !hitTest(target))
			return;

		if (delay > 0 && animationState(hashBytes(id(title), &target, sizeof(target))).elapsed < delay)
			return;

		const Vec2 display = impl->displaySize / impl->scale;
		const float limit = std::min(288.0f, display.x - 40);
		if (limit < 32 || display.y < 48)
			return;
		const Glyph* glyph = icon && impl->iconTexture.id ? findGlyph(impl->iconFont, icon) : nullptr;
		const bool hasIcon = glyph && glyph->size.x > 0 && glyph->size.y > 0;
		const float indent = hasIcon ? 23.0f : 0.0f;
		const float line = std::max(16.0f, lineHeight());
		float width = std::min(limit, measureText(title).x + indent);
		auto& body = impl->tooltipBody;
		body.clear();
		GlyphLookup lookup{ impl->activeFont->font };
		for (std::size_t start = 0; start < description.size();)
		{
			std::size_t end = start;
			std::size_t space = start;
			float length = 0;
			float atSpace = 0;
			while (end < description.size() && description[end] != '\n')
			{
				if (description[end] == ' ')
				{
					space = end;
					atSpace = length;
				}
				auto next = end;
				const auto* letter = lookup(decodeUtf8(description, next));
				float advance = letter ? letter->advance : 0;
				if (letter && end > start)
					advance += lookup.adjustment(static_cast<unsigned char>(description[end - 1]), letter->codepoint);
				if (length + advance > limit && end != start)
				{
					if (space > start)
					{
						end = space;
						length = atSpace;
					}
					break;
				}
				length += advance;
				end = next;
			}
			width = std::max(width, std::min(length, limit));
			body.append(description.substr(start, end - start));
			start = end;
			if (start < description.size() && description[start] == '\n')
				++start;
			while (start < description.size() && description[start] == ' ')
				++start;
			if (start < description.size())
				body.push_back('\n');
		}

		const float height = std::min(display.y - 12, 20 + line + (body.empty() ? 0 : measureText(body).y + 6));
		width += 28;
		const Vec2 mouse = mousePosition();
		const float x = std::clamp(mouse.x + 12, 6.0f, display.x - width - 6);
		const float y = mouse.y + 20 + height <= display.y - 6 ? mouse.y + 20 :
			std::max(6.0f, mouse.y - height - 12);
		const Rect card{ x, y, width, height };
		const auto& colors = impl->theme.colors;
		const float radius = std::max(0.0f, impl->theme.shadows.tooltip);
		beginOverlay({ x - radius, y - radius, width + 2 * radius, height + 2.25f * radius });
		const float rounding = impl->theme.rounding.tooltip;
		shadow(card, colors.tooltipShadow, radius, { 0, radius * 0.25f });
		if (impl->theme.glassTooltips)
		{
			glass(card, colors.glass, rounding, impl->theme.glass);
			strokeRect(card, colors.border, 1.0f, rounding);
		}
		else
		{
			fillRect(card, colors.border, rounding);
			fillRect({ x + 1, y + 1, width - 2, height - 2 }, colors.background, std::max(0.0f, rounding - 1));
		}
		if (hasIcon)
			drawIcon({ x + 14, y + 10 + (line - 16) * 0.5f, 16, 16 }, *glyph, colors.accent);
		fieldText({ x + 14 + indent, y + 10, width - 28 - indent, line }, title, colors.text);
		if (!body.empty())
		{
			pushClipRect({ x + 12, y + 10, width - 24, height - 18 });
			Color muted = colors.text;
			muted.a *= 0.76f;
			text({ x + 14, y + 16 + line }, body, impl->activeFont->font, impl->activeFont->texture, muted);
			popClipRect();
		}
		endOverlay();
	}

	int Context::contextMenu(std::string_view key, std::span<const std::string_view> actions, float width)
	{
		if (actions.empty() || (impl->popups.empty() && !mouseButtonPressed(MouseButton::right)))
			return -1;
		const Rect target = impl->lastItem();
		if (target.width <= 0 || target.height <= 0 || !Impl::visible(impl->toPixels(target), impl->currentClip()))
			return -1;
		const Id menu = hashBytes(id(key), "context", 7);
		const bool opened = mouseButtonPressed(MouseButton::right) && !activeId() && hitTest(target);
		if (opened)
		{
			impl->focusedId = 0;
			setWantCaptureMouse(true);
			openPopup(menu);
		}
		const auto popup = std::find_if(impl->popups.begin(), impl->popups.end(),
			[menu](const auto& entry) { return entry.id == menu; });
		if (popup == impl->popups.end())
			return -1;

		const Vec2 display = impl->displaySize / impl->scale;
		const float height = std::max(impl->theme.sizing.fieldHeight, lineHeight() + 10);
		const int capacity = static_cast<int>((display.y - 10) / height);
		const int rows = std::min({ static_cast<int>(actions.size()), capacity, 10 });
		if (rows < 1 || display.x < 32)
			return -1;
		width = std::clamp(width, 32.0f, display.x);
		if (!beginPopup(menu, { width, rows * height + 10 }, { 5, 5 }))
			return -1;
		const int result = popupOptions(static_cast<std::size_t>(popup - impl->popups.begin()), actions,
			-1, rows, height, opened);
		endPopup();
		return result;
	}

	int Context::popupOptions(std::size_t popupIndex, std::span<const std::string_view> items,
		int selected, int rows, float height, bool opened)
	{
		auto& popup = impl->popups[popupIndex];
		const int count = static_cast<int>(items.size());
		const auto& colors = impl->theme.colors;
		const float rounding = std::min(4.0f, impl->theme.rounding.frame);
		int& first = popup.firstItem;
		int& focus = popup.highlighted;
		if (opened)
			focus = selected >= 0 && selected < count ? selected : 0;
		focus = std::clamp(focus, 0, count - 1);
		const bool top = popupIndex + 1 == impl->popups.size();
		const int direction = top ? int(keyPressed(Key::down)) - int(keyPressed(Key::up)) : 0;
		if (top)
			setWantCaptureKeyboard(true);
		if (direction || opened)
		{
			focus = std::clamp(focus + direction, 0, count - 1);
			first = std::clamp(first, focus - rows + 1, focus);
		}
		if (!impl->activeId && hitTest(popup.rect) && mouseWheel() != 0 && !impl->wheelConsumed)
		{
			first += mouseWheel() > 0 ? -1 : 1;
			impl->wheelConsumed = true;
		}
		first = std::clamp(first, 0, count - rows);
		focus = std::clamp(focus, first, first + rows - 1);
		const Rect content = contentRegion();
		const Vec2 pointer = mousePosition();
		if (!opened && !direction && hitTest(content) &&
			(pointer != popup.lastPointer || mouseWheel() != 0 || mouseButtonPressed(MouseButton::left)))
		{
			const int row = static_cast<int>((pointer.y - content.y) / height);
			focus = first + std::clamp(row, 0, rows - 1);
		}
		popup.lastPointer = pointer;
		int choice = top && keyPressed(Key::enter) ? focus : -1;
		for (int i = first; i < first + rows; ++i)
		{
			const Rect item{ content.x, content.y + (i - first) * height, content.width, height };
			pushId(i);
			const auto option = buttonBehavior(item, {});
			popId();
			const auto t = interaction(option.id, i == focus, option.held);
			if (impl->theme.glassPopups)
			{
				Color focusTint = colors.accent;
				focusTint.a *= 0.16f * t.hover + 0.10f * t.press;
				if (focusTint.a > 0)
					fillRect(item, focusTint, rounding);
			}
			else
				drawHighlight(item, t, rounding);
			fieldText({ item.x + 5, item.y, item.width - 10, height }, items[i],
				i == selected ? colors.accent : colors.text);
			if (option.clicked)
				choice = i;
		}
		if (choice >= 0)
			closeCurrentPopup();
		return choice;
	}

	void Context::openPopup(Id popupId)
	{
		if (popupId == 0)
			return;
		for (const Impl::PopupState& popup : impl->popups)
		{
			if (popup.id == popupId)
				return;
		}

		Impl::PopupState popup;
		popup.id = popupId;
		popup.openPosition = impl->mousePosition;
		popup.submitted = true;
		impl->popups.push_back(popup);
	}

	void Context::openPopup(std::string_view popupId)
	{
		openPopup(id(popupId));
	}

	bool Context::beginPopup(Id popupId, Vec2 size)
	{
		return beginPopup(popupId, size, impl->theme.spacing.windowPadding);
	}

	bool Context::beginPopup(Id popupId, Vec2 size, Vec2 padding)
	{
		if (size.x <= 0.0f || size.y <= 0.0f)
			return false;

		auto it = impl->popups.end();
		for (auto current = impl->popups.begin(); current != impl->popups.end(); ++current)
		{
			if (current->id == popupId)
				it = current;
		}
		if (it == impl->popups.end())
			return false;

		const std::size_t popupIndex = static_cast<std::size_t>(it - impl->popups.begin());
		const Vec2 display{
			impl->displaySize.x / impl->scale,
			impl->displaySize.y / impl->scale
		};
		const float maxX = std::max(0.0f, display.x - size.x);
		const float maxY = std::max(0.0f, display.y - size.y);
		const float x = std::clamp(it->openPosition.x, 0.0f, maxX);
		const float y = std::clamp(it->openPosition.y, 0.0f, maxY);
		const Rect rect{ x, y, size.x, size.y };
		it->openPosition = { x, y };
		it->rect = rect;
		it->submitted = true;

		const Impl::SavedState saved = impl->saveState();
		const auto& motion = impl->theme.motion;
		it->progress = motion.enabled && motion.speed > 0
			? approach(it->progress, true, impl->motionDelta(), motion.popupDuration) : 1.0f;
		const auto opacity = static_cast<std::uint32_t>(64.5f + 192 * ease(Easing::outCubic, it->progress));
		impl->popupFrames.push_back({ saved, popupId, opacity });
		pushLayer(Layer::popup);
		pushZ(static_cast<int>(popupIndex));
		if (impl->hitTestSurface(rect, { Impl::SurfaceKind::popup, popupId }))
			setWantCaptureMouse(true);

		const Theme& theme = impl->theme;
		shadow(rect, theme.colors.popupShadow, theme.shadows.popup, { 0, theme.shadows.popup * 0.25f });
		if (theme.glassPopups)
			glass(rect, theme.colors.glass, theme.rounding.popup, theme.glass);
		else
			fillRect(rect, theme.colors.window, theme.rounding.popup);
		strokeRect(rect, theme.colors.border, 1.0f, theme.rounding.popup);

		const Rect content{
			rect.x + padding.x,
			rect.y + padding.y,
			std::max(0.0f, rect.width - padding.x * 2.0f),
			std::max(0.0f, rect.height - padding.y * 2.0f)
		};
		const Vec2 contentOrigin{ content.x, content.y };
		impl->contentRegion = content;
		impl->padding = {};
		impl->cursorPosition = contentOrigin;
		pushClipRect(content);
		pushId(popupId);
		impl->layoutStack.push_back(impl->makeLayout(
			Impl::LayoutDirection::vertical,
			contentOrigin,
			{},
			content,
			false,
			true));
		return true;
	}

	bool Context::beginPopup(std::string_view popupId, Vec2 size)
	{
		return beginPopup(id(popupId), size);
	}

	void Context::endPopup()
	{
		if (impl->popupFrames.empty())
			return;

		const Impl::SavedState saved = impl->popupFrames.back().saved;
		impl->popupFrames.pop_back();
		impl->restoreState(saved);
	}

	void Context::closeCurrentPopup()
	{
		if (impl->popupFrames.empty())
			return;

		const Id current = impl->popupFrames.back().id;
		for (std::size_t i = 0; i < impl->popups.size(); ++i)
		{
			if (impl->popups[i].id == current)
			{
				impl->popups.resize(i);
				return;
			}
		}
	}

	void Context::beginOverlay(Rect rect)
	{
		const Impl::SavedState saved = impl->saveState();
		impl->overlayFrames.push_back(saved);
		pushLayer(Layer::overlay);
		impl->contentRegion = rect;
		impl->padding = {};
		impl->cursorPosition = { rect.x, rect.y };
		pushClipRect(rect);
		impl->layoutStack.push_back(impl->makeLayout(
			Impl::LayoutDirection::vertical,
			impl->cursorPosition,
			{},
			rect,
			false,
			true));
	}

	void Context::endOverlay()
	{
		if (impl->overlayFrames.empty())
			return;

		const Impl::SavedState saved = impl->overlayFrames.back();
		impl->overlayFrames.pop_back();
		impl->restoreState(saved);
	}

	bool Context::beginChild(std::string_view id, Vec2 size)
	{
		Vec2 finalSize = size;
		const Vec2 available = contentRegionAvail();
		if (finalSize.x <= 0.0f)
			finalSize.x = available.x;
		if (finalSize.y <= 0.0f)
			finalSize.y = available.y;
		if (finalSize.x <= 0.0f || finalSize.y <= 0.0f)
			return false;

		impl->alignCursorX(finalSize.x);
		const Vec2 origin = impl->cursorPosition;
		const Theme& theme = impl->theme;
		const Rect rect{ origin.x, origin.y, finalSize.x, finalSize.y };
		fillRect(rect, theme.colors.child, theme.rounding.child);
		strokeRect(rect, theme.colors.border, 1.0f, theme.rounding.child);
		const bool hovered = hitTest(rect);

		const Rect content{
			rect.x + theme.spacing.windowPadding.x,
			rect.y + theme.spacing.windowPadding.y,
			std::max(0.0f, rect.width - theme.spacing.windowPadding.x * 2.0f),
			std::max(0.0f, rect.height - theme.spacing.windowPadding.y * 2.0f)
		};
		const Id scrollId = this->id(id);
		const float scrollY = std::max(0.0f, impl->scrollYFor(scrollId));
		const Vec2 contentOrigin{ content.x, content.y - scrollY };

		impl->containerStack.push_back({
			Impl::ContainerKind::child,
			impl->saveState(),
			rect,
			content,
			scrollId,
			scrollY,
			hovered
		});
		impl->contentRegion = content;
		impl->padding = {};
		impl->cursorPosition = contentOrigin;
		pushClipRect(content);
		impl->idStack.push_back(scrollId);
		impl->layoutStack.push_back(impl->makeLayout(
			Impl::LayoutDirection::vertical,
			contentOrigin,
			{},
			content,
			false,
			false,
			true));
		return true;
	}

	void Context::endChild()
	{
		std::size_t index = impl->containerStack.size();
		while (index > 0 && impl->containerStack[index - 1].kind == Impl::ContainerKind::columns)
			--index;
		if (index == 0 || impl->containerStack[index - 1].kind != Impl::ContainerKind::child)
			return;

		const Impl::ContainerState state = impl->containerStack[index - 1];
		const std::size_t rootIndex = state.saved.layoutStackSize;
		const float contentHeight = rootIndex < impl->layoutStack.size()
			? impl->layoutStack[rootIndex].extent.y
			: 0.0f;
		const float maxScroll = std::max(0.0f, contentHeight - state.contentRect.height);
		float scrollY = std::clamp(state.scrollY, 0.0f, maxScroll);
		if (impl->mouseWheelDelta != 0.0f && state.hovered && maxScroll > 0.0f && !impl->wheelConsumed)
		{
			scrollY = std::clamp(
				scrollY - impl->mouseWheelDelta * 3.0f * lineHeight(),
				0.0f,
				maxScroll);
			impl->wheelConsumed = true;
		}
		impl->scrollOffsets[state.scrollId] = scrollY;
		impl->containerStack.resize(index - 1);
		impl->restoreState(state.saved);
		advanceCursor({ state.rect.width, state.rect.height });
		drawScrollIndicator(*this, state.contentRect, contentHeight, scrollY, maxScroll, impl->theme);
	}

	void Context::beginSettingRow(std::string_view label, float controlWidth, float height)
	{
		const auto& theme = impl->theme;
		const Vec2 origin = impl->cursorPosition;
		const float width = contentRegionAvail().x;
		if (height <= 0)
			height = std::max(theme.sizing.fieldHeight, frameHeight());
		height = std::max(height, lineHeight());
		const float gap = std::max(0.0f, impl->theme.spacing.itemSpacing.x);
		const float available = label.empty() ? width : width - std::min(width * 0.4f, 64.0f + gap);
		const float right = std::clamp(controlWidth == -1 ? theme.sizing.controlWidth : controlWidth, 0.0f, available);
		const Rect caption{ origin.x, origin.y, width - right - gap, height };
		const Rect clip = impl->currentClip();
		if (clip.width > 0 && clip.height > 0 && Impl::visible(impl->toPixels(caption), clip))
			fieldText(caption, label, theme.colors.text);

		impl->settingRows.push_back({ impl->saveState(), { width, height } });
		const Vec2 start{ origin.x + width - right, origin.y };
		const float top = start.y + impl->activeScrollY();
		const Rect region{ start.x, top, right, std::max(0.0f, impl->contentRegion.bottom() - top) };
		impl->contentRegion = region;
		impl->cursorPosition = start;
		pushId(label);
		pushAlignment(Align::right);
		pushClipRect({ start.x, start.y, right, std::max(0.0f, clip.bottom() / impl->scale - start.y) });
		impl->layoutStack.push_back(impl->makeLayout(Impl::LayoutDirection::vertical, start, {}, region));
	}

	void Context::endSettingRow()
	{
		if (impl->settingRows.empty())
			return;
		const auto row = impl->settingRows.back();
		impl->settingRows.pop_back();
		const float height = std::max(row.size.y, impl->layoutStack.back().extent.y);
		impl->restoreState(row.saved);
		advanceCursor({ row.size.x, height });
	}

	void Context::beginSection(std::string_view title, std::uint32_t icon)
	{
		const auto& theme = impl->theme;
		const Vec2 origin = impl->cursorPosition;
		const float width = contentRegionAvail().x;
		const auto& face = impl->widgetFont(FontRole::heading);
		const float header = std::max({ theme.sizing.sectionHeaderHeight, face.font.lineHeight, icon ? 16.0f : 0.0f });
		const float gap = std::max(0.0f, impl->theme.spacing.itemSpacing.y);
		const Rect heading{ origin.x, origin.y, width, header };
		const Rect clip = impl->currentClip();
		if (width > 0 && clip.width > 0 && clip.height > 0 && Impl::visible(impl->toPixels(heading), clip))
		{
			float offset = 0;
			if (icon && impl->iconTexture.id && width >= 16)
			{
				const Glyph* glyph = findGlyph(impl->iconFont, icon);
				if (glyph && glyph->size.x > 0 && glyph->size.y > 0)
				{
					drawIcon({ origin.x, origin.y + (header - 16) * 0.5f, 16, 16 }, *glyph, theme.colors.accent);
					offset = 16 + impl->theme.spacing.itemSpacing.x;
				}
			}
			fieldText({ origin.x + offset, origin.y, width - offset, header }, title, theme.colors.accent, face.font, face.texture);
		}

		const float padX = std::clamp(theme.spacing.sectionPadding.x, 0.0f, width * 0.5f);
		const float padY = std::max(1.0f, theme.spacing.sectionPadding.y);
		const Rect card{ origin.x, origin.y + header + gap, width, 0 };
		auto& commands = impl->layers[static_cast<std::size_t>(impl->activeLayer())].commands;
		impl->sections.push_back({ impl->saveState(), card, padY, commands.size() });
		commands.emplace_back();

		const Vec2 start{ card.x + padX, card.y + padY };
		const float top = start.y + impl->activeScrollY();
		const Rect region{ start.x, top, width - 2 * padX,
			std::max(0.0f, impl->contentRegion.bottom() - top - padY) };
		impl->contentRegion = region;
		impl->cursorPosition = start;
		impl->padding = { padX, padY };
		pushId(title);
		pushClipRect({ start.x, start.y, region.width, std::max(0.0f, clip.bottom() / impl->scale - start.y) });
		impl->layoutStack.push_back(impl->makeLayout(Impl::LayoutDirection::vertical, start, {}, region));
	}

	void Context::endSection()
	{
		if (impl->sections.empty())
			return;
		const auto section = impl->sections.back();
		impl->sections.pop_back();
		Rect card = section.card;
		card.height = impl->layoutStack.back().extent.y + 2 * section.paddingY;
		impl->restoreState(section.saved);

		auto& commands = impl->layers[static_cast<std::size_t>(impl->activeLayer())].commands;
		const Rect clip = impl->currentClip();
		const Rect rect = impl->toPixels(card);
		const auto& theme = impl->theme;
		const float shadowSize = theme.shadows.enabled && impl->shadowUv.width > 0 && theme.colors.sectionShadow.a > 0
			? theme.shadows.section * impl->scale : 0;
		if (rect.width > 0 && clip.width > 0 && clip.height > 0 &&
			Impl::visible(rect, clip, std::max(2.0f, shadowSize * 1.25f)))
		{
			auto& data = impl->data;
			const auto firstVertex = data.vertices.size();
			const auto offset = static_cast<Index>(data.indices.size());
			if (shadowSize > 0)
				detail::addShadow(data, rect, impl->shadowUv, theme.colors.sectionShadow.packed(),
					shadowSize, { 0, shadowSize * 0.25f });
			const float radius = std::min({ theme.rounding.section * impl->scale, rect.width * 0.5f, rect.height * 0.5f });
			const auto paint = [&](Rect bounds, float rounding, Color color)
			{
				if (rounding > 0)
					detail::addRoundedRectFill(data, bounds, rounding, color.packed(), impl->whiteUv);
				else
					detail::addQuad(data, snapRect(bounds), color.packed(), impl->whiteUv);
			};
			paint(rect, radius, theme.colors.border);
			const float edge = snapThickness(impl->scale);
			if (rect.width > edge * 2 && rect.height > edge * 2)
				paint({ rect.x + edge, rect.y + edge, rect.width - edge * 2, rect.height - edge * 2 },
					radius - edge, theme.colors.child);
			if (impl->activeLayer() == Layer::popup)
				impl->fadePopup(firstVertex);
			commands[section.command] = { offset, static_cast<Index>(data.indices.size() - offset),
				clip, impl->atlasTextureId, impl->currentZ() };
		}
		else
			commands.erase(commands.begin() + section.command);
		advanceCursor({ card.width, card.bottom() - impl->cursorPosition.y });
	}

	void Context::beginGroup()
	{
		impl->layoutStack.push_back(impl->makeLayout(
			Impl::LayoutDirection::vertical,
			impl->cursorPosition,
			{},
			{},
			false,
			false,
			false,
			true));
	}

	void Context::endGroup()
	{
		if (impl->layoutStack.size() <= 1)
			return;

		const Impl::LayoutState state = impl->layoutStack.back();
		if (!state.groupLayout || state.direction != Impl::LayoutDirection::vertical)
			return;

		finishVerticalLayout();
	}

	void Context::startColumn(int index)
	{
		if (impl->containerStack.empty() ||
			impl->containerStack.back().kind != Impl::ContainerKind::columns)
			return;

		const Impl::ContainerState& columns = impl->containerStack.back();
		const float x = columns.columns.origin.x +
			static_cast<float>(index) * (columns.columns.width + columns.columns.gap);
		const Rect region{
			x,
			columns.saved.contentRegion.y,
			columns.columns.width,
			columns.saved.contentRegion.height
		};
		impl->contentRegion = region;
		impl->padding = columns.saved.padding;
		impl->cursorPosition = { x, columns.columns.origin.y };
		pushClipRect(region);
		impl->layoutStack.push_back(impl->makeLayout(
			Impl::LayoutDirection::vertical,
			impl->cursorPosition,
			{},
			region,
			false,
			false,
			false,
			false,
			true));
	}

	bool Context::beginColumns(int count, float gap)
	{
		if (count < 1)
			return false;

		const float resolvedGap = gap < 0.0f ? impl->theme.spacing.itemSpacing.x : gap;
		const float columnWidth =
			(contentRegionAvail().x - resolvedGap * static_cast<float>(count - 1)) /
			static_cast<float>(count);
		if (columnWidth <= 0.0f)
			return false;

		Impl::ContainerState state;
		state.kind = Impl::ContainerKind::columns;
		state.saved = impl->saveState();
		state.scrollY = impl->activeScrollY();
		state.columns.count = count;
		state.columns.index = 0;
		state.columns.gap = resolvedGap;
		state.columns.width = columnWidth;
		state.columns.origin = impl->cursorPosition;
		impl->containerStack.push_back(state);
		startColumn(0);
		return true;
	}

	void Context::nextColumn()
	{
		if (impl->containerStack.empty() ||
			impl->containerStack.back().kind != Impl::ContainerKind::columns)
			return;

		Impl::ContainerState& columns = impl->containerStack.back();
		if (columns.columns.index >= columns.columns.count - 1)
			return;

		const std::size_t rootIndex = columns.saved.layoutStackSize;
		const float columnHeight = rootIndex < impl->layoutStack.size()
			? impl->layoutStack[rootIndex].extent.y
			: 0.0f;
		columns.columns.tallest = std::max(columns.columns.tallest, columnHeight);
		++columns.columns.index;
		impl->layoutStack.resize(columns.saved.layoutStackSize);
		impl->currentClipStack().resize(columns.saved.clipStackSize);
		impl->idStack.resize(columns.saved.idStackSize);
		impl->currentZStack().resize(columns.saved.zStackSize);
		startColumn(columns.columns.index);
	}

	void Context::endColumns()
	{
		if (impl->containerStack.empty() ||
			impl->containerStack.back().kind != Impl::ContainerKind::columns)
			return;

		const Impl::ContainerState state = impl->containerStack.back();
		const std::size_t rootIndex = state.saved.layoutStackSize;
		const float columnHeight = rootIndex < impl->layoutStack.size()
			? impl->layoutStack[rootIndex].extent.y
			: 0.0f;
		const float tallest = std::max(state.columns.tallest, columnHeight);
		const float totalWidth =
			state.columns.width * static_cast<float>(state.columns.count) +
			state.columns.gap * static_cast<float>(state.columns.count - 1);
		impl->containerStack.pop_back();
		impl->restoreState(state.saved);
		advanceCursor({ totalWidth, tallest });
	}

	void Context::pushAlignment(Align align)
	{
		impl->alignmentStack.push_back(align);
	}

	void Context::popAlignment()
	{
		if (!impl->alignmentStack.empty())
			impl->alignmentStack.pop_back();
	}

	const DrawData& Context::drawData() const noexcept
	{
		return impl->data;
	}

	float Context::scale() const noexcept
	{
		return impl->scale;
	}

	void Context::setScale(float value) noexcept
	{
		impl->scale = value > 0.0f ? value : 1.0f;
	}

	Vec2 Context::mousePosition() const noexcept
	{
		return impl->mousePosition;
	}

	bool Context::mouseButtonDown(MouseButton button) const noexcept
	{
		return (impl->mouseButtons & mouseButtonMask(button)) != 0;
	}

	bool Context::mouseButtonPressed(MouseButton button) const noexcept
	{
		return (impl->mouseButtonsPressed & mouseButtonMask(button)) != 0;
	}

	bool Context::mouseButtonReleased(MouseButton button) const noexcept
	{
		return (impl->mouseButtonsReleased & mouseButtonMask(button)) != 0;
	}

	float Context::mouseWheel() const noexcept
	{
		return impl->mouseWheelDelta;
	}

	bool Context::keyDown(Key key) const noexcept
	{
		const auto index = static_cast<std::size_t>(key);
		return index < kKeyStateCount && impl->keysDown[index] != 0;
	}

	bool Context::keyPressed(Key key) const noexcept
	{
		const auto index = static_cast<std::size_t>(key);
		return index < kKeyStateCount && impl->keysPressed[index] != 0;
	}

	bool Context::keyReleased(Key key) const noexcept
	{
		const auto index = static_cast<std::size_t>(key);
		return index < kKeyStateCount && impl->keysReleased[index] != 0;
	}

	float Context::keyDownDuration(Key key) const noexcept
	{
		const auto index = static_cast<std::size_t>(key);
		return index < kKeyStateCount ? impl->keyDownDurations[index] : 0.0f;
	}

	KeyMods Context::keyMods() const noexcept
	{
		std::uint8_t mods = 0;
		if (keyDown(Key::leftControl) || keyDown(Key::rightControl))
			mods |= static_cast<std::uint8_t>(KeyMods::ctrl);
		if (keyDown(Key::leftShift) || keyDown(Key::rightShift))
			mods |= static_cast<std::uint8_t>(KeyMods::shift);
		if (keyDown(Key::leftAlt) || keyDown(Key::rightAlt))
			mods |= static_cast<std::uint8_t>(KeyMods::alt);
		if (keyDown(Key::leftSuper) || keyDown(Key::rightSuper))
			mods |= static_cast<std::uint8_t>(KeyMods::super);
		return static_cast<KeyMods>(mods);
	}

	std::string_view Context::textInput() const noexcept
	{
		return impl->textInput;
	}

	Cursor Context::mouseCursor() const noexcept
	{
		return impl->cursorShape;
	}

	bool Context::wantCaptureMouse() const noexcept
	{
		return impl->wantCaptureMouse || impl->activeId != 0;
	}

	bool Context::wantCaptureKeyboard() const noexcept
	{
		return impl->wantCaptureKeyboard;
	}

	Id Context::hoveredId() const noexcept
	{
		return impl->hoveredId;
	}

	Id Context::activeId() const noexcept
	{
		return impl->activeId;
	}

	Id Context::focusedId() const noexcept
	{
		return impl->focusedId;
	}

	bool Context::isMouseCaptured() const noexcept
	{
		return impl->activeId != 0;
	}

	bool Context::isKeyboardCaptured() const noexcept
	{
		return impl->focusedId != 0;
	}

	bool Context::hitTest(Rect rect) const noexcept
	{
		return impl->hitTestSurface(rect, impl->currentSurface());
	}

	Id Context::id(std::string_view label) const noexcept
	{
		return hashBytes(impl->currentId(), label.data(), label.size());
	}

	Id Context::id(std::uint64_t value) const noexcept
	{
		return hashBytes(impl->currentId(), &value, sizeof(value));
	}

	AnimationState& Context::animationState(Id widget, AnimationState initial)
	{
		const auto frame = impl->frameIndex;
		auto [it, inserted] = impl->animations.try_emplace(widget, initial, frame);
		auto& entry = it->second;
		if (inserted)
			++impl->animationsSeen;
		else if (entry.lastFrame != frame)
		{
			const auto gap = frame - entry.lastFrame;
			if (gap > kAnimationRetention)
				entry.state = initial;
			else
				entry.state.elapsed = gap == 1 ? entry.state.elapsed + impl->frameDelta : 0.0f;
			entry.lastFrame = frame;
			++impl->animationsSeen;
		}
		return entry.state;
	}

	float Context::interpolate(float current, float target, float halfLife) const noexcept
	{
		if (current == target)
			return target;
		return std::lerp(current, target, impl->blendFactor(halfLife));
	}

	Vec2 Context::interpolate(Vec2 current, Vec2 target, float halfLife) const noexcept
	{
		if (current == target)
			return target;
		const float t = impl->blendFactor(halfLife);
		return { std::lerp(current.x, target.x, t), std::lerp(current.y, target.y, t) };
	}

	Color Context::interpolate(Color current, Color target, float halfLife) const noexcept
	{
		const float t = impl->blendFactor(halfLife);
		return { std::lerp(current.r, target.r, t), std::lerp(current.g, target.g, t),
			std::lerp(current.b, target.b, t), std::lerp(current.a, target.a, t) };
	}

	void Context::resetAnimation(Id widget) noexcept
	{
		const auto it = impl->animations.find(widget);
		if (it == impl->animations.end())
			return;
		if (it->second.lastFrame == impl->frameIndex)
			--impl->animationsSeen;
		impl->animations.erase(it);
	}

	void Context::pushId(std::string_view label)
	{
		impl->idStack.push_back(hashBytes(impl->currentId(), label.data(), label.size()));
	}

	void Context::pushId(std::uint64_t value)
	{
		impl->idStack.push_back(hashBytes(impl->currentId(), &value, sizeof(value)));
	}

	void Context::popId()
	{
		if (!impl->idStack.empty())
			impl->idStack.pop_back();
	}

	void Context::setMousePosition(Vec2 position) noexcept
	{
		impl->mousePosition = position;
	}

	void Context::setMouseButtonDown(MouseButton button, bool down) noexcept
	{
		const std::uint8_t mask = mouseButtonMask(button);
		const bool wasDown = (impl->mouseButtons & mask) != 0;
		if (mask == 0 || down == wasDown)
			return;

		if (down)
		{
			impl->mouseButtons |= mask;
			impl->pendingMouseButtonsPressed |= mask;
		}
		else
		{
			impl->mouseButtons &= static_cast<std::uint8_t>(~mask);
			impl->pendingMouseButtonsReleased |= mask;
		}
	}

	void Context::setMouseWheel(float delta) noexcept
	{
		impl->mouseWheelDelta = delta;
	}

	void Context::setKeyDown(Key key, bool down) noexcept
	{
		const auto index = static_cast<std::size_t>(key);
		if (index >= kKeyStateCount)
			return;

		const bool wasDown = impl->keysDown[index] != 0;
		if (down == wasDown)
			return;

		impl->keysDown[index] = down ? 1u : 0u;
		if (down)
			impl->pendingKeysPressed[index] = 1u;
		else
			impl->pendingKeysReleased[index] = 1u;
	}

	void Context::addTextInput(std::uint32_t codepoint)
	{
		if (codepoint == 0 || codepoint > 0x10FFFFu || (codepoint >= 0xD800u && codepoint <= 0xDFFFu))
			return;

		appendUtf8(impl->pendingTextInput, codepoint);
	}

	void Context::setMouseCursor(Cursor cursor) noexcept
	{
		impl->cursorShape = cursor;
	}

	void Context::setWantCaptureMouse(bool value) noexcept
	{
		impl->wantCaptureMouse = value;
	}

	void Context::setWantCaptureKeyboard(bool value) noexcept
	{
		impl->wantCaptureKeyboard = value;
	}

	void Context::setHoveredId(Id value) noexcept
	{
		impl->hoveredId = value;
	}

	void Context::setActiveId(Id value) noexcept
	{
		impl->activeId = value;
		impl->activeIdSeen = value != 0;
	}

	void Context::setFocusedId(Id value) noexcept
	{
		impl->focusedId = value;
	}

	void Context::captureMouse(Id id) noexcept
	{
		impl->activeId = id;
		impl->activeIdSeen = id != 0;
	}

	void Context::captureKeyboard(Id id) noexcept
	{
		impl->focusedId = id;
	}

	void Context::releaseMouseCapture(Id id) noexcept
	{
		if (impl->activeId == id)
		{
			impl->activeId = 0;
			impl->activeIdSeen = false;
		}
	}

	void Context::releaseKeyboardCapture(Id id) noexcept
	{
		if (impl->focusedId == id)
			impl->focusedId = 0;
	}
}
