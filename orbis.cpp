#include "orbis.h"
#include "orbis_draw.h"

namespace orbis
{
	struct Context::Impl
	{
		DrawData data;
		Vec2 displaySize;
		float scale = 1.0f;
		std::vector<Rect> clipStack;

		Rect currentClip() const
		{
			if (!clipStack.empty())
				return clipStack.back();
			return { 0.0f, 0.0f, displaySize.x, displaySize.y };
		}

		template <typename Emit>
		void submit(Emit&& emit, std::uintptr_t textureId = 0)
		{
			const auto before = data.indices.size();
			emit(data);
			const auto count = static_cast<std::uint32_t>(data.indices.size() - before);
			if (count != 0)
				detail::addCommand(data, currentClip(), count, textureId);
		}
	};

	Context::Context()
		: impl(std::make_unique<Impl>())
	{
	}

	Context::~Context() = default;

	void Context::newFrame()
	{
		impl->clipStack.clear();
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

	void Context::fillRect(Rect rect, const Gradient& gradient, float rounding)
	{
		if (rect.width <= 0.0f || rect.height <= 0.0f)
			return;

		impl->submit([&](DrawData& data)
		{
			if (rounding <= 0.0f)
				detail::addQuad(data, rect, gradient);
			else
				detail::addRoundedRectFill(data, rect, rounding, gradient);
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

	void Context::strokeRect(Rect rect, const Gradient& gradient, float thickness, float rounding)
	{
		if (rect.width <= 0.0f || rect.height <= 0.0f || thickness <= 0.0f)
			return;

		if (thickness * 2.0f >= rect.width || thickness * 2.0f >= rect.height)
		{
			fillRect(rect, gradient, rounding);
			return;
		}

		impl->submit([&](DrawData& data)
		{
			if (rounding <= 0.0f)
			{
				const float innerHeight = rect.height - thickness * 2.0f;
				detail::addGradientQuad(data, rect, gradient, { rect.x, rect.y, rect.width, thickness });
				detail::addGradientQuad(data, rect, gradient, { rect.x, rect.bottom() - thickness, rect.width, thickness });
				detail::addGradientQuad(data, rect, gradient, { rect.x, rect.y + thickness, thickness, innerHeight });
				detail::addGradientQuad(data, rect, gradient, { rect.right() - thickness, rect.y + thickness, thickness, innerHeight });
			}
			else
			{
				detail::addRoundedRectStroke(data, rect, rounding, thickness, gradient);
			}
		});
	}

	void Context::line(Vec2 from, Vec2 to, Color color, float thickness)
	{
		line(from, to, color, color, thickness);
	}

	void Context::line(Vec2 from, Vec2 to, Color fromColor, Color toColor, float thickness)
	{
		impl->submit([&](DrawData& data)
		{
			detail::addSegment(data, from, to, fromColor.packed(), toColor.packed(), thickness * 0.5f);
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

		impl->submit([&](DrawData& data)
		{
			detail::addFillCircle(data, center, radius, innerColor.packed(), outerColor.packed());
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

		impl->submit([&](DrawData& data)
		{
			detail::addStrokeCircle(data, center, radius, thickness, innerColor.packed(), outerColor.packed());
		});
	}

	void Context::image(Rect rect, Texture texture, Color tint)
	{
		if (rect.width <= 0.0f || rect.height <= 0.0f || texture.id == 0)
			return;

		impl->submit([&](DrawData& data)
		{
			detail::addImage(data, rect, tint.packed());
		}, texture.id);
	}

	void Context::pushClipRect(Rect rect)
	{
		impl->clipStack.push_back(rect.intersect(impl->currentClip()));
	}

	void Context::popClipRect()
	{
		if (!impl->clipStack.empty())
			impl->clipStack.pop_back();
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
