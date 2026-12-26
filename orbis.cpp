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
