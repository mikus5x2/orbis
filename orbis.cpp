#include "orbis.h"

namespace orbis
{
	struct Context::Impl
	{
		DrawData data;
	};

	Context::Context()
		: impl(std::make_unique<Impl>())
	{
	}

	Context::~Context() = default;

	void Context::newFrame()
	{
		impl->data = {};
	}

	void Context::render()
	{
	}

	const DrawData& Context::drawData() const noexcept
	{
		return impl->data;
	}
}
