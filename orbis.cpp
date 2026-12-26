#include "orbis.h"

namespace orbis
{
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

		auto& data = impl->data;
		const auto baseVertex = static_cast<std::uint32_t>(data.vertices.size());
		const auto baseIndex = static_cast<std::uint32_t>(data.indices.size());
		const std::uint32_t packedColor = color.packed();

		const float left = rect.x;
		const float top = rect.y;
		const float right = rect.right();
		const float bottom = rect.bottom();

		data.vertices.push_back({ { left, top }, { 0.0f, 0.0f }, packedColor });
		data.vertices.push_back({ { right, top }, { 1.0f, 0.0f }, packedColor });
		data.vertices.push_back({ { right, bottom }, { 1.0f, 1.0f }, packedColor });
		data.vertices.push_back({ { left, bottom }, { 0.0f, 1.0f }, packedColor });

		data.indices.push_back(baseVertex + 0);
		data.indices.push_back(baseVertex + 1);
		data.indices.push_back(baseVertex + 2);
		data.indices.push_back(baseVertex + 0);
		data.indices.push_back(baseVertex + 2);
		data.indices.push_back(baseVertex + 3);

		data.commands.push_back({
			.indexOffset = baseIndex,
			.indexCount = 6,
			.clipRect = { 0.0f, 0.0f, impl->displaySize.x, impl->displaySize.y },
			.textureId = 0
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
