#include "orbis_impl_dx11.h"

#pragma comment(lib, "d3d11.lib")

namespace orbis
{
	D3D11Backend::D3D11Backend(ID3D11Device* device, ID3D11DeviceContext* deviceContext)
		: device(device)
		, deviceContext(deviceContext)
	{
	}

	D3D11Backend::~D3D11Backend() = default;

	bool D3D11Backend::valid() const noexcept
	{
		return device.Get() != nullptr && deviceContext.Get() != nullptr;
	}

	void D3D11Backend::draw(const DrawData&)
	{
	}
}
