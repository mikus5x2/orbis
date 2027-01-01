#pragma once

#include <cstdint>
#include <functional>
#include <initializer_list>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace orbis
{
	struct Vec2
	{
		float x = 0.0f;
		float y = 0.0f;

		constexpr Vec2 operator+(Vec2 other) const noexcept { return { x + other.x, y + other.y }; }
		constexpr Vec2 operator-(Vec2 other) const noexcept { return { x - other.x, y - other.y }; }
		constexpr Vec2 operator*(Vec2 other) const noexcept { return { x * other.x, y * other.y }; }
		constexpr Vec2 operator/(Vec2 other) const noexcept { return { x / other.x, y / other.y }; }
		constexpr Vec2 operator*(float scalar) const noexcept { return { x * scalar, y * scalar }; }
		constexpr Vec2 operator/(float scalar) const noexcept { return { x / scalar, y / scalar }; }

		constexpr Vec2& operator+=(Vec2 other) noexcept
		{
			x += other.x;
			y += other.y;
			return *this;
		}

		constexpr Vec2& operator-=(Vec2 other) noexcept
		{
			x -= other.x;
			y -= other.y;
			return *this;
		}

		constexpr Vec2& operator*=(float scalar) noexcept
		{
			x *= scalar;
			y *= scalar;
			return *this;
		}

		constexpr bool operator==(const Vec2&) const noexcept = default;
	};

	constexpr Vec2 operator*(float scalar, Vec2 vector) noexcept { return vector * scalar; }

	struct Rect
	{
		float x = 0.0f;
		float y = 0.0f;
		float width = 0.0f;
		float height = 0.0f;

		constexpr float right() const noexcept { return x + width; }
		constexpr float bottom() const noexcept { return y + height; }

		constexpr bool contains(Vec2 point) const noexcept
		{
			return point.x >= x && point.y >= y && point.x < right() && point.y < bottom();
		}

		constexpr Rect intersect(const Rect& other) const noexcept
		{
			const float left = x > other.x ? x : other.x;
			const float top = y > other.y ? y : other.y;
			const float rightEdge = right() < other.right() ? right() : other.right();
			const float bottomEdge = bottom() < other.bottom() ? bottom() : other.bottom();
			const float clippedWidth = rightEdge > left ? rightEdge - left : 0.0f;
			const float clippedHeight = bottomEdge > top ? bottomEdge - top : 0.0f;
			return { left, top, clippedWidth, clippedHeight };
		}
	};

	struct Color
	{
		float r = 0.0f;
		float g = 0.0f;
		float b = 0.0f;
		float a = 1.0f;

		static constexpr Color hex(std::uint32_t rgb, float alpha = 1.0f) noexcept
		{
			return {
				static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
				static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
				static_cast<float>(rgb & 0xFF) / 255.0f,
				alpha
			};
		}

		constexpr std::uint32_t packed() const noexcept
		{
			const auto byte = [](float value) noexcept
			{
				const float clamped = value < 0.0f ? 0.0f : value > 1.0f ? 1.0f : value;
				return static_cast<std::uint32_t>(clamped * 255.0f + 0.5f);
			};

			return byte(r) | (byte(g) << 8) | (byte(b) << 16) | (byte(a) << 24);
		}
	};

	enum class MouseButton : std::uint8_t
	{
		left,
		right,
		middle
	};

	constexpr std::uint8_t mouseButtonMask(MouseButton button) noexcept
	{
		return static_cast<std::uint8_t>(1u << static_cast<unsigned>(button));
	}

	enum class Key : std::uint8_t
	{
		a, b, c, d, e, f, g, h, i, j, k, l, m,
		n, o, p, q, r, s, t, u, v, w, x, y, z,
		digit0, digit1, digit2, digit3, digit4, digit5, digit6, digit7, digit8, digit9,
		f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12,
		escape, tab, capsLock, space, enter, backspace,
		insert, deleteKey, home, end, pageUp, pageDown,
		up, down, left, right,
		leftShift, rightShift, leftControl, rightControl,
		leftAlt, rightAlt, leftSuper, rightSuper,
		minus, equal, leftBracket, rightBracket, backslash,
		semicolon, apostrophe, grave, comma, period, slash,
		printScreen, scrollLock, pause, menu,
		numLock, numpad0, numpad1, numpad2, numpad3, numpad4,
		numpad5, numpad6, numpad7, numpad8, numpad9,
		numpadMultiply, numpadAdd, numpadSubtract, numpadDecimal, numpadDivide, none
	};

	enum class KeyMods : std::uint8_t
	{
		none = 0,
		ctrl = 1u << 0,
		shift = 1u << 1,
		alt = 1u << 2,
		super = 1u << 3
	};

	constexpr KeyMods operator|(KeyMods a, KeyMods b) noexcept
	{
		return static_cast<KeyMods>(static_cast<std::uint8_t>(a) | static_cast<std::uint8_t>(b));
	}

	constexpr KeyMods operator&(KeyMods a, KeyMods b) noexcept
	{
		return static_cast<KeyMods>(static_cast<std::uint8_t>(a) & static_cast<std::uint8_t>(b));
	}

	enum class BindMode : std::uint8_t
	{
		toggle,
		hold
	};

	struct KeyBinding
	{
		Key key = Key::none;
		KeyMods mods = KeyMods::none;
		BindMode mode = BindMode::toggle;
		bool enabled = true;

		bool operator==(const KeyBinding&) const noexcept = default;
	};

	enum class Layer : std::uint8_t
	{
		background,
		window,
		popup,
		overlay,
		foreground
	};

	enum class Align : std::uint8_t
	{
		left,
		center,
		right
	};

	enum class Cursor : std::uint8_t
	{
		arrow,
		text,
		hand,
		crosshair,
		resizeHorizontal,
		resizeVertical,
		resizeAll,
		resizeDiagonal,
		notAllowed,
		wait
	};

	struct Gradient
	{
		Color topLeft;
		Color topRight;
		Color bottomRight;
		Color bottomLeft;
	};

	struct Image
	{
		std::uint32_t width = 0;
		std::uint32_t height = 0;
		std::vector<std::uint8_t> pixels;
	};

	struct Texture
	{
		std::uintptr_t id = 0;
		std::uint32_t width = 0;
		std::uint32_t height = 0;
	};

	struct Glyph
	{
		std::uint32_t codepoint = 0;
		Rect uv;
		Vec2 offset;
		Vec2 size;
		float advance = 0.0f;
		Vec2 inkCenterOffset;
	};

	struct Font
	{
		struct Kerning
		{
			static constexpr int first = 32;
			static constexpr int count = 95;
			float pairs[count][count]{};
		};

		std::vector<Glyph> glyphs;
		float size = 0.0f;
		float ascent = 0.0f;
		float descent = 0.0f;
		float lineGap = 0.0f;
		float lineHeight = 0.0f;
		std::shared_ptr<const Kerning> kerning;
	};

	struct FontAtlas
	{
		Image image;
		std::vector<Font> fonts;
		Vec2 whiteUv;
		Rect shadowUv;
		Rect glowUv;
		Rect cornerUv;
	};

	struct FontSource
	{
		const char* path = nullptr;
		float size = 0.0f;
		std::vector<std::uint32_t> codepoints;
	};

	Image loadImage(const char* path);
	Image loadImage(const char* path, std::uint32_t maxSide);
	FontAtlas loadFontAtlas(const std::vector<FontSource>& sources, float scale = 1.0f);
	void appendUtf8(std::string& output, std::uint32_t codepoint);

	enum class FontRole : std::uint8_t
	{
		body,
		heading,
		caption
	};

	enum class Easing : std::uint8_t
	{
		linear,
		inQuad,
		outQuad,
		inOutQuad,
		outCubic,
		smoothstep
	};

	constexpr float ease(Easing curve, float t) noexcept
	{
		if (t <= 0.0f) return 0.0f;
		if (t >= 1.0f) return 1.0f;
		const float u = 1.0f - t;
		switch (curve)
		{
		case Easing::inQuad: return t * t;
		case Easing::outQuad: return t * (2.0f - t);
		case Easing::inOutQuad: return t < 0.5f ? 2 * t * t : 1 - 2 * u * u;
		case Easing::outCubic: return 1 - u * u * u;
		case Easing::smoothstep: return t * t * (3 - 2 * t);
		default: return t;
		}
	}

	struct GlassStyle
	{
		float blur = 3.5f;
		float opacity = 0.78f;
		float refraction = 0.8f;
		float highlight = 0.15f;
	};

	struct Theme
	{
		struct Colors
		{
			Color background = Color::hex(0x1E1E1E);
			Color window = Color::hex(0x252526);
			Color child = Color::hex(0x2D2D30);
			Color text = Color::hex(0xFFFFFF);
			Color textDisabled = Color::hex(0x808080);
			Color border = Color::hex(0x3F3F46);
			Color button = Color::hex(0x1E1E1E);
			Color buttonHovered = Color::hex(0x2D2D2D);
			Color buttonActive = Color::hex(0x4A4A4A);
			Color accent = Color::hex(0x7B8FCB);
			Color canvas{ 0.047f, 0.047f, 0.06f, 1.0f };
			Color danger = Color::hex(0xF07880);
			Color tooltipShadow = Color::hex(0, 0.46f);
			Color pickerShadow = Color::hex(0, 0.75f);
			Color hueShadow = Color::hex(0, 0.24f);
			Color checkerLight = Color::hex(0xCCCCCC);
			Color checkerDark = Color::hex(0x999999);
			Color windowShadow = Color::hex(0, 0.52f);
			Color sectionShadow = Color::hex(0, 0.22f);
			Color popupShadow = Color::hex(0, 0.54f);
			Color glass = Color::hex(0x202024);
		};

		struct Rounding
		{
			float window = 0.0f;
			float child = 0.0f;
			float frame = 6.0f;
			float popup = 10.0f;
			float section = 6.0f;
			float tooltip = 10.0f;
		};

		struct Spacing
		{
			Vec2 itemSpacing{ 8.0f, 6.0f };
			Vec2 windowPadding{ 1.0f, 1.0f };
			Vec2 framePadding{ 8.0f, 4.0f };
			float indent = 20.0f;
			Vec2 sectionPadding{ 12.0f, 10.0f };
			Vec2 pagePadding{ 12.0f, 12.0f };
		};

		struct Sizing
		{
			float controlWidth = 112.0f;
			float fieldHeight = 28.0f;
			float comboHeight = 26.0f;
			float rowHeight = 24.0f;
			float tabHeight = 32.0f;
			float sectionHeaderHeight = 18.0f;
			float progressHeight = 6.0f;
			float sidebarWidth = 56.0f;
			float sidebarItemSize = 38.0f;
			float sidebarGap = 6.0f;
		};

		struct Shadows
		{
			bool enabled = true;
			float window = 24.0f;
			float section = 8.0f;
			float popup = 18.0f;
			float tooltip = 14.0f;
		};

		struct Glow
		{
			bool enabled = true;
			float intensity = 0.18f;
			float radius = 8.0f;
		};

		struct Motion
		{
			bool enabled = true;
			float speed = 1.0f;
			float hoverDuration = 0.12f;
			float pressDuration = 0.065f;
			float toggleDuration = 0.16f;
			float tabDuration = 0.18f;
			float popupDuration = 0.14f;
		};

		struct Icons
		{
			std::uint32_t keyboard = 0;
			std::uint32_t mode = 0;
			std::uint32_t power = 0;
			std::uint32_t copy = 0;
			std::uint32_t reset = 0;
			std::uint32_t remove = 0;
		};

		Colors colors;
		Rounding rounding;
		Spacing spacing;
		Icons icons;
		Sizing sizing;
		Motion motion;
		Shadows shadows;
		Glow glow;
		GlassStyle glass;
		bool glassPopups = false;
		bool liquidToggles = false;
		bool glassTooltips = false;
		bool glassInputs = false;
	};

	using Index = std::uint32_t;
	using Id = std::uint64_t;

	struct AnimationState
	{
		float hover = 0.0f;
		float press = 0.0f;
		float selection = 0.0f;
		float visibility = 0.0f;
		float elapsed = 0.0f;
		float value = 0.0f;
	};

	struct Vertex
	{
		Vec2 position;
		Vec2 uv;
		std::uint32_t color = 0xFFFFFFFF;
	};

	struct DrawCommand
	{
		std::uint32_t indexOffset = 0;
		std::uint32_t indexCount = 0;
		Rect clipRect;
		std::uintptr_t textureId = 0;
		int z = 0;
		std::uint32_t backdrop = 0;
	};

	struct Backdrop
	{
		Rect bounds;
		float rounding;
		GlassStyle style;
		Vec2 light{ -0.5f, -0.866f };
	};

	struct DrawData
	{
		Vec2 displaySize;
		std::vector<Vertex> vertices;
		std::vector<Index> indices;
		std::vector<DrawCommand> commands;
		std::vector<Backdrop> backdrops;
	};

	enum class PassLoad : std::uint8_t
	{
		clear,
		preserve
	};

	struct RenderPass
	{
		Texture target;
		PassLoad load = PassLoad::clear;
		Color clear{ 0, 0, 0, 0 };
	};

	struct OutputPass
	{
		Vec2 displaySize;
	};

	enum class Effect : std::uint8_t
	{
		composite,
		alphaMask,
		grayscale,
		blurHorizontal,
		blurVertical
	};

	enum class EffectBlend : std::uint8_t
	{
		over,
		replace,
		additive
	};

	struct EffectCommand
	{
		Texture source;
		Effect effect = Effect::composite;
		EffectBlend blend = EffectBlend::over;
		Rect destination{};
		Rect uv{ 0, 0, 1, 1 };
		Color tint{ 1, 1, 1, 1 };
		float sigma = 2.0f;
		float rounding = 0.0f;
	};

	using RenderCommand = std::variant<RenderPass, OutputPass, std::reference_wrapper<const DrawData>, EffectCommand>;

	class Context;

	class DrawList
	{
	public:
		void shadow(Rect rect, Color color, float radius, Vec2 offset = {});
		void glow(Rect rect, Color color, float radius);
		void fillRect(Rect rect, Color color, float rounding = 0.0f);
		void fillRect(Rect rect, const Gradient& gradient, float rounding = 0.0f);
		void strokeRect(Rect rect, Color color, float thickness = 1.0f, float rounding = 0.0f);
		void strokeRect(Rect rect, const Gradient& gradient, float thickness = 1.0f, float rounding = 0.0f);
		void line(Vec2 from, Vec2 to, Color color, float thickness = 1.0f);
		void line(Vec2 from, Vec2 to, Color fromColor, Color toColor, float thickness = 1.0f);
		void fillCircle(Vec2 center, float radius, Color color);
		void fillCircle(Vec2 center, float radius, Color innerColor, Color outerColor);
		void strokeCircle(Vec2 center, float radius, Color color, float thickness = 1.0f);
		void strokeCircle(Vec2 center, float radius, Color innerColor, Color outerColor, float thickness = 1.0f);
		void image(Rect rect, Texture texture, Color tint = { 1.0f, 1.0f, 1.0f, 1.0f });
		void text(Vec2 position, std::string_view text, const Font& font, Texture texture,
			Color color = { 1.0f, 1.0f, 1.0f, 1.0f });

	private:
		friend class Context;
		DrawList(Context& context, Layer layer) noexcept;
		Context* context = nullptr;
		Layer layer = Layer::background;
	};

	class Context
	{
	public:
		Context();
		~Context();

		void newFrame();
		void newFrame(float deltaSeconds);
		void render();
		void backdropBlur(Rect rect, float sigma, float rounding = 0.0f);
		void glass(Rect rect, Color tint, float rounding, GlassStyle style);
		void shadow(Rect rect, Color color, float radius, Vec2 offset = {});
		void glow(Rect rect, Color color, float radius);
		void fillRect(Rect rect, Color color, float rounding = 0.0f);
		void fillRect(Rect rect, const Gradient& gradient, float rounding = 0.0f);
		void strokeRect(Rect rect, Color color, float thickness = 1.0f, float rounding = 0.0f);
		void strokeRect(Rect rect, const Gradient& gradient, float thickness = 1.0f, float rounding = 0.0f);
		void line(Vec2 from, Vec2 to, Color color, float thickness = 1.0f);
		void line(Vec2 from, Vec2 to, Color fromColor, Color toColor, float thickness = 1.0f);
		void fillCircle(Vec2 center, float radius, Color color);
		void fillCircle(Vec2 center, float radius, Color innerColor, Color outerColor);
		void strokeCircle(Vec2 center, float radius, Color color, float thickness = 1.0f);
		void strokeCircle(Vec2 center, float radius, Color innerColor, Color outerColor, float thickness = 1.0f);
		void image(Rect rect, Texture texture, Color tint = { 1.0f, 1.0f, 1.0f, 1.0f });
		void text(Vec2 position, std::string_view text, const Font& font, Texture texture,
			Color color = { 1.0f, 1.0f, 1.0f, 1.0f });
		void text(std::string_view value);
		void text(std::string_view value, Color color);
		void heading(std::string_view value);
		void caption(std::string_view value);
		void label(std::string_view caption);
		void label(std::string_view caption, std::string_view value);
		Vec2 measureText(std::string_view value) const noexcept;
		Vec2 measureText(std::string_view value, FontRole role) const noexcept;
		bool button(Rect rect, std::string_view label, const Font& font, Texture texture, const Theme& theme);
		bool button(Vec2 size, std::string_view label, const Font& font, Texture texture, const Theme& theme);
		bool button(Vec2 size, std::string_view label);
		bool button(std::string_view label);
		bool iconButton(Vec2 size, std::string_view key, std::uint32_t icon);
		bool iconButton(std::string_view key, std::uint32_t icon);
		bool checkbox(std::string_view label, bool& value, std::uint32_t icon = 0);
		bool toggle(std::string_view label, bool& value, std::uint32_t icon = 0);
		bool sliderInt(std::string_view label, int& value, int minValue, int maxValue,
			std::string_view suffix = {});
		bool sliderFloat(std::string_view label, float& value, float minValue, float maxValue,
			std::string_view suffix = {}, int precision = 2);
		bool combo(std::string_view label, int& selected, std::span<const std::string_view> items,
			float width = -1.0f);
		bool dropdown(std::string_view key, int& selected, std::span<const std::string_view> items,
			float width = -1.0f);
		bool combo(std::string_view label, int& selected, std::initializer_list<std::string_view> items,
			float width = -1.0f)
		{
			return combo(label, selected, std::span<const std::string_view>(items), width);
		}
		bool dropdown(std::string_view key, int& selected, std::initializer_list<std::string_view> items,
			float width = -1.0f)
		{
			return dropdown(key, selected, std::span<const std::string_view>(items), width);
		}
		bool tabs(std::string_view key, int& selected, std::span<const std::string_view> labels);
		bool sidebar(std::string_view key, int& selected, std::span<const std::uint32_t> icons);
		bool tabs(std::string_view key, int& selected, std::initializer_list<std::string_view> labels)
		{
			return tabs(key, selected, std::span<const std::string_view>(labels));
		}
		bool sidebar(std::string_view key, int& selected, std::initializer_list<std::uint32_t> icons)
		{
			return sidebar(key, selected, std::span<const std::uint32_t>(icons));
		}
		bool colorPicker(std::string_view label, Color& color);
		bool checkbox(std::string_view label, bool& value, Color& color, std::uint32_t icon = 0);
		bool toggle(std::string_view label, bool& value, Color& color, std::uint32_t icon = 0);
		bool inlineColorPicker(std::string_view key, Color& color, float height = 144.0f);
		bool inputText(std::string_view key, std::string& value, std::string_view placeholder = {});
		bool inputInt(std::string_view label, int& value, int minValue = std::numeric_limits<int>::lowest(),
			int maxValue = (std::numeric_limits<int>::max)(), int step = 1);
		bool inputFloat(std::string_view label, float& value, float minValue = std::numeric_limits<float>::lowest(),
			float maxValue = (std::numeric_limits<float>::max)(), float step = 0.1f, int precision = 2);
		void setClipboardCallbacks(std::function<std::string()> read, std::function<bool(std::string_view)> write);
		void setIconFont(const Font& font, Texture texture);
		Vec2 measureText(std::string_view text, const Font& font) const noexcept;
		void setAtlas(Texture texture, Vec2 whiteUv, Rect shadowUv = {});
		void setFontAtlas(const FontAtlas& atlas, Texture texture);
		void setFont(const Font& font, Texture texture);
		void setFont(FontRole role, const Font& font, Texture texture);
		void pushFont(FontRole role);
		void popFont() noexcept;
		float lineHeight() const noexcept;
		float frameHeight() const noexcept;
		void setTheme(const Theme& theme);
		const Theme& theme() const noexcept;
		void pushColor(Color Theme::Colors::* field, Color value);
		void popColor(std::size_t count = 1) noexcept;
		void pushStyle(float Theme::Rounding::* field, float value);
		void pushStyle(float Theme::Spacing::* field, float value);
		void pushStyle(float Theme::Sizing::* field, float value);
		void pushStyle(float Theme::Shadows::* field, float value);
		void pushStyle(float Theme::Glow::* field, float value);
		void pushStyle(float GlassStyle::* field, float value);
		void pushStyle(Vec2 Theme::Spacing::* field, Vec2 value);
		void popStyle(std::size_t count = 1) noexcept;
		DrawList backgroundDrawList() noexcept;
		DrawList foregroundDrawList() noexcept;
		void pushLayer(Layer layer);
		void popLayer();
		void pushZ(int z);
		void popZ();
		void pushClipRect(Rect rect);
		void popClipRect();
		void setDisplaySize(Vec2 size) noexcept;
		Vec2 cursorPosition() const noexcept;
		void setCursorPosition(Vec2 position) noexcept;
		Rect contentRegion() const noexcept;
		void setContentRegion(Rect region) noexcept;
		Vec2 contentRegionAvail() const noexcept;
		void pushPadding(Vec2 padding);
		void popPadding();
		Vec2 padding() const noexcept;
		Vec2 itemSpacing() const noexcept;
		void setItemSpacing(Vec2 spacing) noexcept;
		void advanceCursor(Vec2 itemSize) noexcept;
		template<typename DrawRow>
		void virtualList(int count, float rowHeight, DrawRow&& drawRow)
		{
			if (count <= 0 || !(rowHeight > 0))
				return;
			const Vec2 origin = cursorPosition();
			const float step = rowHeight + itemSpacing().y;
			const auto [first, end] = visibleRows(count, rowHeight, step);
			for (int i = first; i < end; ++i)
			{
				setCursorPosition({ origin.x, origin.y + i * step });
				pushId(i);
				drawRow(i);
				popId();
			}
			if (end < count || first == end)
			{
				setCursorPosition({ origin.x, origin.y + (count - 1) * step });
				advanceCursor({ contentRegionAvail().x, rowHeight });
			}
		}
		void beginVertical();
		void endVertical();
		void beginHorizontal();
		void endHorizontal();
		void sameLine(float spacing = -1.0f) noexcept;
		void separator(std::string_view label = {});
		void progressBar(float fraction, Vec2 size = {});
		void progressBar(std::string_view label, float fraction, Vec2 size = {});
		void spacing() noexcept;
		void dummy(Vec2 size) noexcept;
		bool beginWindow(std::string_view title, Rect rect);
		bool beginTitlelessWindow(std::string_view key, Rect rect, Vec2 dragSize);
		void endWindow();
		bool isWindowFocused() const noexcept;
		bool keyBind(std::string_view label, KeyBinding& binding);
		bool bindingActive(const KeyBinding& binding) const noexcept;
		void tooltip(std::string_view title, std::string_view description = {}, std::uint32_t icon = 0,
			float delay = 0.4f);
		int contextMenu(std::string_view key, std::span<const std::string_view> actions, float width = 180.0f);
		int contextMenu(std::string_view key, std::initializer_list<std::string_view> actions, float width = 180.0f)
		{
			return contextMenu(key, std::span<const std::string_view>(actions), width);
		}
		void openPopup(Id id);
		void openPopup(std::string_view id);
		bool beginPopup(Id id, Vec2 size);
		bool beginPopup(std::string_view id, Vec2 size);
		void endPopup();
		void closeCurrentPopup();
		void beginOverlay(Rect rect);
		void endOverlay();
		bool beginChild(std::string_view id, Vec2 size);
		void endChild();
		void beginSettingRow(std::string_view label, float controlWidth = -1.0f, float height = 0.0f);
		void endSettingRow();
		void beginSection(std::string_view title, std::uint32_t icon = 0);
		void endSection();
		void beginGroup();
		void endGroup();
		bool beginColumns(int count, float gap = -1.0f);
		void nextColumn();
		void endColumns();
		void pushAlignment(Align align);
		void popAlignment();
		const DrawData& drawData() const noexcept;
		float scale() const noexcept;
		void setScale(float value) noexcept;
		Vec2 mousePosition() const noexcept;
		bool mouseButtonDown(MouseButton button) const noexcept;
		bool mouseButtonPressed(MouseButton button) const noexcept;
		bool mouseButtonReleased(MouseButton button) const noexcept;
		float mouseWheel() const noexcept;
		bool keyDown(Key key) const noexcept;
		bool keyPressed(Key key) const noexcept;
		bool keyReleased(Key key) const noexcept;
		float keyDownDuration(Key key) const noexcept;
		KeyMods keyMods() const noexcept;
		std::string_view textInput() const noexcept;
		Cursor mouseCursor() const noexcept;
		bool wantCaptureMouse() const noexcept;
		bool wantCaptureKeyboard() const noexcept;
		Id hoveredId() const noexcept;
		Id activeId() const noexcept;
		Id focusedId() const noexcept;
		bool isMouseCaptured() const noexcept;
		bool isKeyboardCaptured() const noexcept;
		bool hitTest(Rect rect) const noexcept;
		Id id(std::string_view label) const noexcept;
		Id id(std::uint64_t value) const noexcept;
		AnimationState& animationState(Id widget, AnimationState initial = {});
		void resetAnimation(Id widget) noexcept;
		float interpolate(float current, float target, float halfLife = 0.06f) const noexcept;
		Vec2 interpolate(Vec2 current, Vec2 target, float halfLife = 0.06f) const noexcept;
		Color interpolate(Color current, Color target, float halfLife = 0.06f) const noexcept;
		void pushId(std::string_view label);
		void pushId(std::uint64_t value);
		void popId();
		void setMousePosition(Vec2 position) noexcept;
		void setMouseButtonDown(MouseButton button, bool down) noexcept;
		void setMouseWheel(float delta) noexcept;
		void setKeyDown(Key key, bool down) noexcept;
		void addTextInput(std::uint32_t codepoint);
		void setMouseCursor(Cursor cursor) noexcept;
		void setWantCaptureMouse(bool value) noexcept;
		void setWantCaptureKeyboard(bool value) noexcept;
		void setHoveredId(Id value) noexcept;
		void setActiveId(Id value) noexcept;
		void setFocusedId(Id value) noexcept;
		void captureMouse(Id id) noexcept;
		void captureKeyboard(Id id) noexcept;
		void releaseMouseCapture(Id id) noexcept;
		void releaseKeyboardCapture(Id id) noexcept;

		Context(const Context&) = delete;
		Context& operator=(const Context&) = delete;
		Context(Context&&) = delete;
		Context& operator=(Context&&) = delete;

	private:
		friend class DrawList;
		bool beginWindowImpl(std::string_view title, Rect rect, const Vec2* dragSize);
		struct Impl;
		struct Typeface;
		struct RowRange { int first, end; };
		RowRange visibleRows(int count, float height, float step) const noexcept;
		std::unique_ptr<Impl> impl;
		void beginDrawList(Layer layer) noexcept;
		void endDrawList() noexcept;
		struct ButtonState
		{
			bool visible = false;
			bool hovered = false;
			bool held = false;
			bool clicked = false;
			Id id = 0;
		};

		struct Interaction
		{
			float hover;
			float press;
			float selection;
		};

		Interaction interaction(Id widget, bool hovered, bool held, int selection = -1);
		Color buttonColor(ButtonState state, const Theme::Colors& colors);
		void drawHighlight(Rect bounds, Interaction motion, float rounding);
		void glassField(Rect field, float hover, float focus, const Theme& theme);
		void accentGlow(Rect rect, float strength);

		struct NumericInput;
		bool editField(std::string_view key, std::string& buffer, std::string_view placeholder, NumericInput* number,
			const Rect* hexField = nullptr);
		ButtonState buttonBehavior(Rect rect, std::string_view key);
		template <typename T>
		bool slider(std::string_view label, T& value, T minValue, T maxValue,
			std::string_view suffix, int precision);
		bool beginPopup(Id popupId, Vec2 size, Vec2 padding);
		int popupOptions(std::size_t popupIndex, std::span<const std::string_view> items, int selected,
			int rows, float height, bool opened);
		bool choiceField(std::string_view key, int& selected, std::span<const std::string_view> items,
			float width, bool showLabel);
		int navigationBehavior(Id group, int& selected, Rect first, float step, int count, bool vertical);
		const Glyph* controlIcon(std::uint32_t icon) const noexcept;
		void drawIcon(Rect rect, const Glyph& glyph, Color color);
		void fieldText(Rect bounds, std::string_view value, Color color);
		void fieldText(Rect bounds, std::string_view value, Color color, const Font& font, Texture texture);
		void layoutText(std::string_view value, Color color, const Typeface& face);
		Color drawBoolean(Rect frame, bool value, bool isSwitch, ButtonState state);
		bool pickerBody(std::string_view key, Color& color, float height, bool preview);
		void editHex(Id stateId, Color& color, Rect hex);
		bool colorDrag(Id control, bool hovered);
		bool settingControl(std::string_view label, Color* swatchColor, bool* value, bool isSwitch, std::uint32_t icon);
		bool booleanControl(std::string_view label, bool& value, bool isSwitch, std::uint32_t icon);
		bool buttonFrame(Rect rect, std::string_view key, const Theme& theme, bool& clicked);
		bool textButton(Rect rect, std::string_view label, const Font& font, Texture texture,
			const Theme& theme, const Vec2* measured);
		void finishVerticalLayout();
		void startColumn(int index);
	};
}
