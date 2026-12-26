#include "orbis.h"

#include <cmath>

namespace orbis
{
	namespace
	{
		void addQuad(DrawData& data, Rect rect, std::uint32_t color)
		{
			const auto baseVertex = static_cast<std::uint32_t>(data.vertices.size());
			const float left = rect.x;
			const float top = rect.y;
			const float right = rect.right();
			const float bottom = rect.bottom();

			data.vertices.push_back({ { left, top }, { 0.0f, 0.0f }, color });
			data.vertices.push_back({ { right, top }, { 1.0f, 0.0f }, color });
			data.vertices.push_back({ { right, bottom }, { 1.0f, 1.0f }, color });
			data.vertices.push_back({ { left, bottom }, { 0.0f, 1.0f }, color });

			data.indices.push_back(baseVertex + 0);
			data.indices.push_back(baseVertex + 1);
			data.indices.push_back(baseVertex + 2);
			data.indices.push_back(baseVertex + 0);
			data.indices.push_back(baseVertex + 2);
			data.indices.push_back(baseVertex + 3);
		}

		bool addSegment(DrawData& data, Vec2 from, Vec2 to, std::uint32_t color, float halfThickness)
		{
			const float dx = to.x - from.x;
			const float dy = to.y - from.y;
			const float lengthSq = dx * dx + dy * dy;
			if (halfThickness <= 0.0f || lengthSq <= 1e-12f)
				return false;

			const float scale = halfThickness / std::sqrt(lengthSq);
			const float nx = -dy * scale;
			const float ny = dx * scale;
			const auto baseVertex = static_cast<std::uint32_t>(data.vertices.size());

			data.vertices.push_back({ { from.x + nx, from.y + ny }, { 0.0f, 0.0f }, color });
			data.vertices.push_back({ { to.x + nx, to.y + ny }, { 1.0f, 0.0f }, color });
			data.vertices.push_back({ { to.x - nx, to.y - ny }, { 1.0f, 1.0f }, color });
			data.vertices.push_back({ { from.x - nx, from.y - ny }, { 0.0f, 1.0f }, color });

			data.indices.push_back(baseVertex + 0);
			data.indices.push_back(baseVertex + 1);
			data.indices.push_back(baseVertex + 2);
			data.indices.push_back(baseVertex + 0);
			data.indices.push_back(baseVertex + 2);
			data.indices.push_back(baseVertex + 3);
			return true;
		}

		constexpr float kTwoPi = 6.28318530717958647692f;

		int arcSegments(float radius, float sweep)
		{
			const float base = std::ceil(radius * 0.5f);
			const float full = base < 8.0f ? 8.0f : base > 128.0f ? 128.0f : base;
			const float scaled = std::ceil(full * std::abs(sweep) / kTwoPi);
			return scaled < 1.0f ? 1 : static_cast<int>(scaled);
		}

		void addCircleFan(DrawData& data, Vec2 center, float radius, std::uint32_t color, int segments)
		{
			const auto baseVertex = static_cast<std::uint32_t>(data.vertices.size());
			data.vertices.push_back({ center, { 0.5f, 0.5f }, color });

			for (int i = 0; i < segments; ++i)
			{
				const float angle = kTwoPi * static_cast<float>(i) / static_cast<float>(segments);
				const float c = std::cos(angle);
				const float s = std::sin(angle);
				data.vertices.push_back({
					{ center.x + c * radius, center.y + s * radius },
					{ 0.5f + c * 0.5f, 0.5f + s * 0.5f },
					color
				});
			}

			for (int i = 0; i < segments; ++i)
			{
				const std::uint32_t current = baseVertex + 1 + static_cast<std::uint32_t>(i);
				const std::uint32_t next = baseVertex + 1 + static_cast<std::uint32_t>((i + 1) % segments);
				data.indices.push_back(baseVertex);
				data.indices.push_back(current);
				data.indices.push_back(next);
			}
		}

		void addRing(DrawData& data, Vec2 center, float radius, float startAngle, float sweep,
			float halfThickness, std::uint32_t color, int segments)
		{
			const float outerRadius = radius + halfThickness;
			const float innerRadius = radius - halfThickness;
			const auto baseVertex = static_cast<std::uint32_t>(data.vertices.size());

			for (int i = 0; i <= segments; ++i)
			{
				const float angle = startAngle + sweep * static_cast<float>(i) / static_cast<float>(segments);
				const float c = std::cos(angle);
				const float s = std::sin(angle);
				const Vec2 uv{ 0.5f + c * 0.5f, 0.5f + s * 0.5f };

				data.vertices.push_back({ { center.x + c * outerRadius, center.y + s * outerRadius }, uv, color });
				data.vertices.push_back({ { center.x + c * innerRadius, center.y + s * innerRadius }, uv, color });
			}

			for (int i = 0; i < segments; ++i)
			{
				const std::uint32_t outer = baseVertex + static_cast<std::uint32_t>(i) * 2;
				const std::uint32_t inner = outer + 1;
				data.indices.push_back(outer);
				data.indices.push_back(inner);
				data.indices.push_back(outer + 2);
				data.indices.push_back(outer + 2);
				data.indices.push_back(inner);
				data.indices.push_back(inner + 2);
			}
		}

		void addCommand(DrawData& data, Vec2 displaySize, std::uint32_t indexCount)
		{
			const Rect clip{ 0.0f, 0.0f, displaySize.x, displaySize.y };
			const auto offset = static_cast<std::uint32_t>(data.indices.size()) - indexCount;

			if (!data.commands.empty())
			{
				auto& last = data.commands.back();
				if (last.textureId == 0 &&
					last.clipRect.x == clip.x && last.clipRect.y == clip.y &&
					last.clipRect.width == clip.width && last.clipRect.height == clip.height)
				{
					last.indexCount += indexCount;
					return;
				}
			}

			data.commands.push_back({ .indexOffset = offset, .indexCount = indexCount,
									  .clipRect = clip, .textureId = 0 });
		}
	}

	struct Context::Impl
	{
		DrawData data;
		Vec2 displaySize;
		float scale = 1.0f;
	};

	Context::Context()
		: impl(std::make_unique<Impl>())
	{
	}

	Context::~Context() = default;

	void Context::newFrame()
	{
		impl->data.displaySize = impl->displaySize;
		impl->data.vertices.clear();
		impl->data.indices.clear();
		impl->data.commands.clear();
	}

	void Context::render()
	{
	}

	void Context::fillRect(Rect rect, Color color)
	{
		if (rect.width <= 0.0f || rect.height <= 0.0f)
			return;

		addQuad(impl->data, rect, color.packed());
		addCommand(impl->data, impl->displaySize, 6);
	}

	void Context::strokeRect(Rect rect, Color color, float thickness)
	{
		if (rect.width <= 0.0f || rect.height <= 0.0f || thickness <= 0.0f)
			return;

		if (thickness * 2.0f >= rect.width || thickness * 2.0f >= rect.height)
		{
			fillRect(rect, color);
			return;
		}

		const std::uint32_t packedColor = color.packed();
		const float innerHeight = rect.height - thickness * 2.0f;

		addQuad(impl->data, { rect.x, rect.y, rect.width, thickness }, packedColor);
		addQuad(impl->data, { rect.x, rect.bottom() - thickness, rect.width, thickness }, packedColor);
		addQuad(impl->data, { rect.x, rect.y + thickness, thickness, innerHeight }, packedColor);
		addQuad(impl->data, { rect.right() - thickness, rect.y + thickness, thickness, innerHeight }, packedColor);
		addCommand(impl->data, impl->displaySize, 24);
	}

	void Context::line(Vec2 from, Vec2 to, Color color, float thickness)
	{
		const auto indexBefore = impl->data.indices.size();
		if (!addSegment(impl->data, from, to, color.packed(), thickness * 0.5f))
			return;

		addCommand(impl->data, impl->displaySize, static_cast<std::uint32_t>(impl->data.indices.size() - indexBefore));
	}

	void Context::fillCircle(Vec2 center, float radius, Color color)
	{
		if (radius <= 0.0f)
			return;

		const int segments = arcSegments(radius, kTwoPi);
		const auto indexBefore = impl->data.indices.size();
		addCircleFan(impl->data, center, radius, color.packed(), segments);
		addCommand(impl->data, impl->displaySize, static_cast<std::uint32_t>(impl->data.indices.size() - indexBefore));
	}

	void Context::strokeCircle(Vec2 center, float radius, Color color, float thickness)
	{
		if (radius <= 0.0f || thickness <= 0.0f)
			return;

		const float halfThickness = thickness * 0.5f;
		if (halfThickness >= radius)
		{
			fillCircle(center, radius + halfThickness, color);
			return;
		}

		const int segments = arcSegments(radius, kTwoPi);
		const auto indexBefore = impl->data.indices.size();
		addRing(impl->data, center, radius, 0.0f, kTwoPi, halfThickness, color.packed(), segments);
		addCommand(impl->data, impl->displaySize, static_cast<std::uint32_t>(impl->data.indices.size() - indexBefore));
	}

	void Context::arc(Vec2 center, float radius, float startAngle, float endAngle, Color color, float thickness)
	{
		if (radius <= 0.0f || thickness <= 0.0f)
			return;

		const float sweep = endAngle - startAngle;
		if (std::abs(sweep) <= 1e-6f)
			return;

		if (std::abs(sweep) >= kTwoPi)
		{
			strokeCircle(center, radius, color, thickness);
			return;
		}

		const float halfThickness = thickness * 0.5f;
		if (halfThickness >= radius)
		{
			fillCircle(center, radius + halfThickness, color);
			return;
		}

		const int segments = arcSegments(radius, sweep);
		const auto indexBefore = impl->data.indices.size();
		addRing(impl->data, center, radius, startAngle, sweep, halfThickness, color.packed(), segments);
		addCommand(impl->data, impl->displaySize, static_cast<std::uint32_t>(impl->data.indices.size() - indexBefore));
	}

	void Context::setDisplaySize(Vec2 size) noexcept
	{
		impl->displaySize = size;
		impl->data.displaySize = size;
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
		impl->scale = value;
	}
}
