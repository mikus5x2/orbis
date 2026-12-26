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
