#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include "../orbis.h"

namespace orbis
{
	class D3D11Backend
	{
	public:
		D3D11Backend(ID3D11Device* device, ID3D11DeviceContext* deviceContext);
		~D3D11Backend();

		D3D11Backend(const D3D11Backend&) = delete;
		D3D11Backend& operator=(const D3D11Backend&) = delete;

		bool valid() const noexcept;
		void draw(const DrawData& data);

	private:
		Microsoft::WRL::ComPtr<ID3D11Device> device;
		Microsoft::WRL::ComPtr<ID3D11DeviceContext> deviceContext;
	};
}
