#include "orbis.h"
#include "orbis_draw.h"

namespace orbis
{
	struct Context::Impl
	{
		DrawData data;
		Vec2 displaySize;
		float scale = 1.0f;

		template <typename Emit>
		void submit(Emit&& emit)
		{
			const auto before = data.indices.size();
			emit(data);
			const auto count = static_cast<std::uint32_t>(data.indices.size() - before);
			if (count != 0)
				detail::addCommand(data, displaySize, count);
		}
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

	void Context::fillRect(Rect rect, Color color, float rounding)
	{
		if (rect.width <= 0.0f || rect.height <= 0.0f)
			return;

		impl->submit([&](DrawData& data)
		{
			if (rounding <= 0.0f)
				detail::addQuad(data, rect, color.packed());
			else
				detail::addRoundedRectFill(data, rect, rounding, color.packed());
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

		const std::uint32_t packedColor = color.packed();
		impl->submit([&](DrawData& data)
		{
			if (rounding <= 0.0f)
			{
				const float innerHeight = rect.height - thickness * 2.0f;
				detail::addQuad(data, { rect.x, rect.y, rect.width, thickness }, packedColor);
				detail::addQuad(data, { rect.x, rect.bottom() - thickness, rect.width, thickness }, packedColor);
				detail::addQuad(data, { rect.x, rect.y + thickness, thickness, innerHeight }, packedColor);
				detail::addQuad(data, { rect.right() - thickness, rect.y + thickness, thickness, innerHeight }, packedColor);
			}
			else
			{
				detail::addRoundedRectStroke(data, rect, rounding, thickness, packedColor);
			}
		});
	}

	void Context::line(Vec2 from, Vec2 to, Color color, float thickness)
	{
		impl->submit([&](DrawData& data)
		{
			detail::addSegment(data, from, to, color.packed(), thickness * 0.5f);
		});
	}

	void Context::fillCircle(Vec2 center, float radius, Color color)
	{
		if (radius <= 0.0f)
			return;

		impl->submit([&](DrawData& data)
		{
			detail::addFillCircle(data, center, radius, color.packed());
		});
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

		impl->submit([&](DrawData& data)
		{
			detail::addStrokeCircle(data, center, radius, thickness, color.packed());
		});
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
