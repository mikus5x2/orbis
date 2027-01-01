#include "orbis_impl_dx11.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <utility>
#include <d3dcompiler.h>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

namespace orbis
{
	namespace
	{
		constexpr D3D11_INPUT_ELEMENT_DESC kInputElements[] =
		{
			{ "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(Vertex, position), D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(Vertex, uv), D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, offsetof(Vertex, color), D3D11_INPUT_PER_VERTEX_DATA, 0 },
		};

		static_assert(sizeof(Vertex) == 20);

		struct EffectConstants
		{
			Rect uv;
			Color tint;
			UINT mode;
			UINT premultiplied;
			UINT padding[2];
		};

		static_assert(sizeof(EffectConstants) == 48);
		constexpr UINT kEffectSlot = 1;

		bool validEffect(const EffectCommand& effect)
		{
			const auto& rect = effect.destination;
			const bool full = rect.x == 0 && rect.y == 0 && rect.width == 0 && rect.height == 0;
			return effect.effect <= Effect::grayscale && effect.blend <= EffectBlend::additive
				&& (full || (rect.width > 0 && rect.height > 0
					&& rect.x >= D3D11_VIEWPORT_BOUNDS_MIN && rect.y >= D3D11_VIEWPORT_BOUNDS_MIN
					&& rect.right() <= D3D11_VIEWPORT_BOUNDS_MAX && rect.bottom() <= D3D11_VIEWPORT_BOUNDS_MAX))
				&& std::isfinite(effect.uv.x) && std::isfinite(effect.uv.y)
				&& std::isfinite(effect.uv.width) && std::isfinite(effect.uv.height);
		}

		void clearTarget(ID3D11DeviceContext* context, ID3D11RenderTargetView* target, Color color)
		{
			const float rgba[]{ color.r * color.a, color.g * color.a, color.b * color.a, color.a };
			context->ClearRenderTargetView(target, rgba);
		}

		UINT growCapacity(UINT current, UINT required)
		{
			UINT capacity = current != 0 ? current : 1024;
			while (capacity < required)
				capacity *= 2;
			return capacity;
		}
	}

	struct D3D11Backend::EffectState
	{
		EffectConstants constants{};
		ID3D11ShaderResourceView* source = nullptr;
		EffectBlend blend = EffectBlend::over;
		bool bound = false;
	};

	D3D11Backend::D3D11Backend(ID3D11Device* device, ID3D11DeviceContext* deviceContext)
		: device(device)
		, deviceContext(deviceContext)
	{
		if (this->device.Get() && this->deviceContext.Get())
			createDeviceObjects();
	}

	D3D11Backend::~D3D11Backend() = default;

	bool D3D11Backend::valid() const noexcept
	{
		return device.Get() != nullptr
			&& deviceContext.Get() != nullptr
			&& vertexShader.Get() != nullptr
			&& pixelShader.Get() != nullptr
			&& inputLayout.Get() != nullptr
			&& rasterizerState.Get() != nullptr
			&& blendState.Get() != nullptr
			&& depthStencilState.Get() != nullptr
			&& constantBuffer.Get() != nullptr
			&& vertexBuffer.Get() != nullptr
			&& indexBuffer.Get() != nullptr
			&& whiteTexture.Get() != nullptr
			&& samplerState.Get() != nullptr;
	}

	bool D3D11Backend::prepare(const DrawData& data)
	{
		return valid() && !data.vertices.empty() && !data.indices.empty() && !data.commands.empty()
			&& updateProjection(data.displaySize) && updateVertexBuffer(data.vertices) && updateIndexBuffer(data.indices);
	}

	void D3D11Backend::drawFinalPass(const DrawData& data)
	{
		if (prepare(data))
			submit(data);
	}

	void D3D11Backend::bindTarget(ID3D11RenderTargetView* target)
	{
		ID3D11ShaderResourceView* empty = nullptr;
		deviceContext->PSSetShaderResources(0, 1, &empty);
		deviceContext->OMSetRenderTargets(1, &target, nullptr);
	}

	template<typename Submit>
	bool D3D11Backend::withState(bool targets, bool effects, Submit&& render)
	{
		constexpr UINT maxRects = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
		std::array<D3D11_VIEWPORT, maxRects> oldViewports;
		UINT viewportCount = maxRects;
		deviceContext->RSGetViewports(&viewportCount, oldViewports.data());
		std::array<D3D11_RECT, maxRects> oldScissors;
		UINT scissorCount = maxRects;
		deviceContext->RSGetScissorRects(&scissorCount, oldScissors.data());

		Microsoft::WRL::ComPtr<ID3D11RasterizerState> oldRasterizerState;
		deviceContext->RSGetState(oldRasterizerState.GetAddressOf());

		FLOAT oldBlendFactor[4]{};
		UINT oldSampleMask = 0;
		Microsoft::WRL::ComPtr<ID3D11BlendState> oldBlendState;
		deviceContext->OMGetBlendState(oldBlendState.GetAddressOf(), oldBlendFactor, &oldSampleMask);

		UINT oldStencilRef = 0;
		Microsoft::WRL::ComPtr<ID3D11DepthStencilState> oldDepthStencilState;
		deviceContext->OMGetDepthStencilState(oldDepthStencilState.GetAddressOf(), &oldStencilRef);

		Microsoft::WRL::ComPtr<ID3D11InputLayout> oldInputLayout;
		deviceContext->IAGetInputLayout(oldInputLayout.GetAddressOf());

		Microsoft::WRL::ComPtr<ID3D11Buffer> oldVertexBuffer;
		UINT oldVertexStride = 0;
		UINT oldVertexOffset = 0;
		deviceContext->IAGetVertexBuffers(0, 1, oldVertexBuffer.GetAddressOf(), &oldVertexStride, &oldVertexOffset);

		Microsoft::WRL::ComPtr<ID3D11Buffer> oldIndexBuffer;
		DXGI_FORMAT oldIndexFormat = DXGI_FORMAT_UNKNOWN;
		UINT oldIndexOffset = 0;
		deviceContext->IAGetIndexBuffer(oldIndexBuffer.GetAddressOf(), &oldIndexFormat, &oldIndexOffset);

		D3D11_PRIMITIVE_TOPOLOGY oldTopology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
		deviceContext->IAGetPrimitiveTopology(&oldTopology);

		Microsoft::WRL::ComPtr<ID3D11VertexShader> oldVertexShader;
		deviceContext->VSGetShader(oldVertexShader.GetAddressOf(), nullptr, nullptr);
		Microsoft::WRL::ComPtr<ID3D11Buffer> oldVSConstantBuffer;
		deviceContext->VSGetConstantBuffers(0, 1, oldVSConstantBuffer.GetAddressOf());

		Microsoft::WRL::ComPtr<ID3D11GeometryShader> oldGeometryShader;
		deviceContext->GSGetShader(oldGeometryShader.GetAddressOf(), nullptr, nullptr);
		Microsoft::WRL::ComPtr<ID3D11HullShader> oldHullShader;
		deviceContext->HSGetShader(oldHullShader.GetAddressOf(), nullptr, nullptr);
		Microsoft::WRL::ComPtr<ID3D11DomainShader> oldDomainShader;
		deviceContext->DSGetShader(oldDomainShader.GetAddressOf(), nullptr, nullptr);

		Microsoft::WRL::ComPtr<ID3D11PixelShader> oldPixelShader;
		deviceContext->PSGetShader(oldPixelShader.GetAddressOf(), nullptr, nullptr);
		Microsoft::WRL::ComPtr<ID3D11SamplerState> oldPSSampler;
		deviceContext->PSGetSamplers(0, 1, oldPSSampler.GetAddressOf());
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> oldPSResource;
		deviceContext->PSGetShaderResources(0, 1, oldPSResource.GetAddressOf());

		constexpr UINT maxTargets = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;
		std::array<ID3D11RenderTargetView*, maxTargets> oldTargets{};
		Microsoft::WRL::ComPtr<ID3D11DepthStencilView> oldDepth;
		if (targets)
			deviceContext->OMGetRenderTargets(maxTargets, oldTargets.data(), oldDepth.GetAddressOf());
		Microsoft::WRL::ComPtr<ID3D11Buffer> oldPSConstants;
		if (effects)
			deviceContext->PSGetConstantBuffers(kEffectSlot, 1, oldPSConstants.GetAddressOf());

		const bool success = render(oldTargets[0]);

		if (effects)
			deviceContext->PSSetConstantBuffers(kEffectSlot, 1, oldPSConstants.GetAddressOf());
		if (targets)
		{
			UINT count = maxTargets;
			while (count && !oldTargets[count - 1])
				--count;
			deviceContext->OMSetRenderTargets(count, oldTargets.data(), oldDepth.Get());
			for (UINT i = 0; i < count; ++i)
				if (oldTargets[i])
					oldTargets[i]->Release();
		}

		deviceContext->RSSetViewports(viewportCount, viewportCount != 0 ? oldViewports.data() : nullptr);
		deviceContext->RSSetScissorRects(scissorCount, scissorCount != 0 ? oldScissors.data() : nullptr);
		deviceContext->RSSetState(oldRasterizerState.Get());
		deviceContext->OMSetBlendState(oldBlendState.Get(), oldBlendFactor, oldSampleMask);
		deviceContext->OMSetDepthStencilState(oldDepthStencilState.Get(), oldStencilRef);
		deviceContext->IASetInputLayout(oldInputLayout.Get());
		ID3D11Buffer* oldVertexBufferPtr = oldVertexBuffer.Get();
		deviceContext->IASetVertexBuffers(0, 1, &oldVertexBufferPtr, &oldVertexStride, &oldVertexOffset);
		deviceContext->IASetIndexBuffer(oldIndexBuffer.Get(), oldIndexFormat, oldIndexOffset);
		deviceContext->IASetPrimitiveTopology(oldTopology);
		deviceContext->VSSetShader(oldVertexShader.Get(), nullptr, 0);
		ID3D11Buffer* oldVSConstantBufferPtr = oldVSConstantBuffer.Get();
		deviceContext->VSSetConstantBuffers(0, 1, &oldVSConstantBufferPtr);
		deviceContext->GSSetShader(oldGeometryShader.Get(), nullptr, 0);
		deviceContext->HSSetShader(oldHullShader.Get(), nullptr, 0);
		deviceContext->DSSetShader(oldDomainShader.Get(), nullptr, 0);
		deviceContext->PSSetShader(oldPixelShader.Get(), nullptr, 0);
		ID3D11SamplerState* oldPSSamplerPtr = oldPSSampler.Get();
		deviceContext->PSSetSamplers(0, 1, &oldPSSamplerPtr);
		ID3D11ShaderResourceView* oldPSResourcePtr = oldPSResource.Get();
		deviceContext->PSSetShaderResources(0, 1, &oldPSResourcePtr);
		return success;
	}

	void D3D11Backend::draw(const DrawData& data)
	{
		if (prepare(data))
			withState(false, false, [&](ID3D11RenderTargetView*)
			{
				submit(data);
				return true;
			});
	}

	void D3D11Backend::submit(const DrawData& data)
	{
		const D3D11_VIEWPORT viewport{ 0.0f, 0.0f, data.displaySize.x, data.displaySize.y, 0.0f, 1.0f };
		deviceContext->RSSetViewports(1, &viewport);
		deviceContext->RSSetState(rasterizerState.Get());
		deviceContext->OMSetBlendState(blendState.Get(), nullptr, 0xFFFFFFFF);
		deviceContext->OMSetDepthStencilState(depthStencilState.Get(), 0);

		const UINT stride = sizeof(Vertex);
		const UINT offset = 0;

		deviceContext->IASetInputLayout(inputLayout.Get());
		deviceContext->IASetVertexBuffers(0, 1, vertexBuffer.GetAddressOf(), &stride, &offset);
		deviceContext->IASetIndexBuffer(indexBuffer.Get(), DXGI_FORMAT_R32_UINT, 0);
		deviceContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		deviceContext->VSSetShader(vertexShader.Get(), nullptr, 0);
		deviceContext->VSSetConstantBuffers(0, 1, constantBuffer.GetAddressOf());
		deviceContext->GSSetShader(nullptr, nullptr, 0);
		deviceContext->HSSetShader(nullptr, nullptr, 0);
		deviceContext->DSSetShader(nullptr, nullptr, 0);
		deviceContext->PSSetShader(pixelShader.Get(), nullptr, 0);
		deviceContext->PSSetSamplers(0, 1, samplerState.GetAddressOf());

		const LONG width = static_cast<LONG>(data.displaySize.x);
		const LONG height = static_cast<LONG>(data.displaySize.y);
		D3D11_RECT lastScissor{};
		ID3D11ShaderResourceView* lastView = nullptr;
		bool premultiplied = false;
		bool hasScissor = false;

		for (const DrawCommand& command : data.commands)
		{
			if (command.indexCount == 0)
				continue;

			const D3D11_RECT scissor{
				std::clamp(static_cast<LONG>(std::floor(command.clipRect.x)), 0L, width),
				std::clamp(static_cast<LONG>(std::floor(command.clipRect.y)), 0L, height),
				std::clamp(static_cast<LONG>(std::ceil(command.clipRect.right())), 0L, width),
				std::clamp(static_cast<LONG>(std::ceil(command.clipRect.bottom())), 0L, height)
			};

			if (scissor.left >= scissor.right || scissor.top >= scissor.bottom)
				continue;

			ID3D11ShaderResourceView* view = whiteTexture.Get();
			bool isTarget = false;
			if (command.textureId != 0 && command.textureId <= textures.size())
			{
				const auto& texture = textures[static_cast<std::size_t>(command.textureId - 1)];
				if (texture.view)
				{
					view = texture.view.Get();
					isTarget = texture.target != nullptr;
				}
			}

			if (!hasScissor || lastScissor.left != scissor.left || lastScissor.top != scissor.top ||
				lastScissor.right != scissor.right || lastScissor.bottom != scissor.bottom)
			{
				deviceContext->RSSetScissorRects(1, &scissor);
				lastScissor = scissor;
				hasScissor = true;
			}

			if (lastView != view)
			{
				if (premultiplied != isTarget)
				{
					deviceContext->PSSetShader(isTarget ? targetShader.Get() : pixelShader.Get(), nullptr, 0);
					deviceContext->OMSetBlendState(isTarget ? targetBlendState.Get() : blendState.Get(), nullptr, 0xFFFFFFFF);
					premultiplied = isTarget;
				}
				deviceContext->PSSetShaderResources(0, 1, &view);
				lastView = view;
			}

			deviceContext->DrawIndexed(command.indexCount, command.indexOffset, 0);
		}
	}

	Texture D3D11Backend::createTexture(const Image& image)
	{
		if (!device || image.width == 0 || image.height == 0)
			return {};

		const std::size_t expected = static_cast<std::size_t>(image.width) * image.height * 4;
		if (image.pixels.size() < expected)
			return {};

		auto view = createTextureView(image.pixels.data(), image.width, image.height);
		if (!view)
			return {};

		textures.push_back({ std::move(view), {}, image.width, image.height });
		return { static_cast<std::uintptr_t>(textures.size()), image.width, image.height };
	}

	void D3D11Backend::destroyTexture(Texture texture)
	{
		if (texture.id == 0 || texture.id > textures.size())
			return;

		textures[static_cast<std::size_t>(texture.id - 1)] = {};
	}

	D3D11Backend::TextureSlot* D3D11Backend::renderTarget(Texture texture) noexcept
	{
		if (!texture.id || texture.id > textures.size())
			return nullptr;
		auto& slot = textures[texture.id - 1];
		return slot.target ? &slot : nullptr;
	}

	bool D3D11Backend::allocateTarget(TextureSlot& slot, UINT width, UINT height)
	{
		if (!valid() || !width || !height || width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
			height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)
			return false;
		if (slot.width == width && slot.height == height)
			return true;
		if (!targetShader && !createTargetPipeline())
			return false;

		D3D11_TEXTURE2D_DESC desc{};
		desc.Width = width;
		desc.Height = height;
		desc.MipLevels = 1;
		desc.ArraySize = 1;
		desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.SampleDesc.Count = 1;
		desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

		Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
		TextureSlot next;
		if (FAILED(device->CreateTexture2D(&desc, nullptr, texture.GetAddressOf())) ||
			FAILED(device->CreateRenderTargetView(texture.Get(), nullptr, next.target.GetAddressOf())) ||
			FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, next.view.GetAddressOf())))
			return false;

		next.width = width;
		next.height = height;
		slot = std::move(next);
		return true;
	}

	Texture D3D11Backend::createRenderTarget(UINT width, UINT height)
	{
		TextureSlot slot;
		if (!allocateTarget(slot, width, height))
			return {};
		textures.push_back(std::move(slot));
		return { textures.size(), width, height };
	}

	bool D3D11Backend::resizeRenderTarget(Texture& texture, UINT width, UINT height)
	{
		auto* slot = renderTarget(texture);
		if (!slot || !allocateTarget(*slot, width, height))
			return false;
		texture.width = width;
		texture.height = height;
		return true;
	}

	bool D3D11Backend::drawToTexture(Texture texture, const DrawData& data, Color clear)
	{
		const RenderCommand commands[]{ RenderPass{ texture, PassLoad::clear, clear }, std::cref(data) };
		return execute(commands);
	}

	bool D3D11Backend::execute(std::span<const RenderCommand> commands)
	{
		if (commands.empty())
			return true;
		if (!valid() || deviceContext->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
			return false;

		Vec2 size{};
		std::uintptr_t destination = 0;
		bool output = false;
		bool effects = false;
		bool geometry = false;
		for (const auto& command : commands)
		{
			if (const auto* pass = std::get_if<RenderPass>(&command))
			{
				const auto* slot = renderTarget(pass->target);
				if (output || !slot || pass->load > PassLoad::preserve ||
					pass->target.width != slot->width || pass->target.height != slot->height)
					return false;
				destination = pass->target.id;
				size = { float(slot->width), float(slot->height) };
			}
			else if (const auto* screen = std::get_if<OutputPass>(&command))
			{
				size = screen->displaySize;
				if (output || !(size.x >= 1 && size.y >= 1 && size.x <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION
					&& size.y <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION))
					return false;
				output = true;
				destination = 0;
			}
			else if (!destination && !output)
				return false;
			else if (const auto* effect = std::get_if<EffectCommand>(&command))
			{
				const auto source = effect->source.id;
				if (!source || source == destination || source > textures.size() || !validEffect(*effect))
					return false;
				const auto& slot = textures[source - 1];
				if (!slot.view || effect->source.width != slot.width || effect->source.height != slot.height)
					return false;
				effects = true;
			}
			else
			{
				const auto& data = std::get<std::reference_wrapper<const DrawData>>(command).get();
				if (data.displaySize != size || (!data.commands.empty() && (data.vertices.empty() || data.indices.empty())))
					return false;
				geometry |= !data.commands.empty();
				for (const auto& draw : data.commands)
				{
					if (draw.indexOffset > data.indices.size() || draw.indexCount > data.indices.size() - draw.indexOffset)
						return false;
					if (draw.textureId && (draw.textureId == destination || draw.textureId > textures.size()
						|| !textures[draw.textureId - 1].view))
						return false;
				}
			}
		}
		if (!effects && !geometry && !output)
		{
			for (const auto& command : commands)
			{
				const auto* pass = std::get_if<RenderPass>(&command);
				if (pass && pass->load == PassLoad::clear)
					clearTarget(deviceContext.Get(), textures[pass->target.id - 1].target.Get(), pass->clear);
			}
			return true;
		}
		if (effects && !effectConstants && !createEffectPipeline())
			return false;

		return withState(true, effects, [&](ID3D11RenderTargetView* target)
		{
			return (!output || target) && runPasses(commands, target);
		});
	}

	bool D3D11Backend::runPasses(std::span<const RenderCommand> commands, ID3D11RenderTargetView* output)
	{
		Vec2 size{};
		ID3D11RenderTargetView* bound = nullptr;
		const DrawData* uploaded = nullptr;
		EffectState state;
		for (const auto& command : commands)
		{
			if (const auto* pass = std::get_if<RenderPass>(&command))
			{
				const auto& slot = textures[pass->target.id - 1];
				size = { float(slot.width), float(slot.height) };
				if (bound != slot.target.Get())
				{
					bound = slot.target.Get();
					bindTarget(bound);
					state.source = nullptr;
				}
				if (pass->load == PassLoad::clear)
					clearTarget(deviceContext.Get(), bound, pass->clear);
			}
			else if (const auto* screen = std::get_if<OutputPass>(&command))
			{
				size = screen->displaySize;
				bindTarget(output);
				state.source = nullptr;
			}
			else if (const auto* effect = std::get_if<EffectCommand>(&command))
			{
				if (!submitEffect(*effect, size, state))
					return false;
			}
			else
			{
				const auto& data = std::get<std::reference_wrapper<const DrawData>>(command).get();
				if (data.commands.empty())
					continue;
				if (uploaded != &data && !prepare(data))
					return false;
				uploaded = &data;
				submit(data);
				state.bound = false;
			}
		}
		return true;
	}

	bool D3D11Backend::submitEffect(const EffectCommand& effect, Vec2 size, EffectState& state)
	{
		const auto& source = textures[effect.source.id - 1];
		const EffectConstants constants{ effect.uv, effect.tint, static_cast<UINT>(effect.effect),
			source.target ? 1u : 0u, {} };
		if (!state.bound || std::memcmp(&constants, &state.constants, sizeof(constants)) != 0)
		{
			D3D11_MAPPED_SUBRESOURCE mapped{};
			if (FAILED(deviceContext->Map(effectConstants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
				return false;
			std::memcpy(mapped.pData, &constants, sizeof(constants));
			deviceContext->Unmap(effectConstants.Get(), 0);
			state.constants = constants;
		}

		if (!state.bound)
		{
			deviceContext->IASetInputLayout(nullptr);
			deviceContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
			deviceContext->RSSetState(rasterizerState.Get());
			deviceContext->OMSetDepthStencilState(depthStencilState.Get(), 0);
			deviceContext->VSSetShader(effectVertexShader.Get(), nullptr, 0);
			deviceContext->GSSetShader(nullptr, nullptr, 0);
			deviceContext->HSSetShader(nullptr, nullptr, 0);
			deviceContext->DSSetShader(nullptr, nullptr, 0);
			deviceContext->PSSetShader(effectPixelShader.Get(), nullptr, 0);
			deviceContext->PSSetSamplers(0, 1, samplerState.GetAddressOf());
			deviceContext->PSSetConstantBuffers(kEffectSlot, 1, effectConstants.GetAddressOf());
		}
		const auto& rect = effect.destination;
		const D3D11_VIEWPORT viewport{ rect.x, rect.y, rect.width ? rect.width : size.x,
			rect.height ? rect.height : size.y, 0, 1 };
		const D3D11_RECT clip{ 0, 0, static_cast<LONG>(size.x), static_cast<LONG>(size.y) };
		deviceContext->RSSetViewports(1, &viewport);
		deviceContext->RSSetScissorRects(1, &clip);
		if (!state.bound || state.blend != effect.blend)
		{
			ID3D11BlendState* blend = nullptr;
			if (effect.blend == EffectBlend::over)
				blend = targetBlendState.Get();
			else if (effect.blend == EffectBlend::additive)
				blend = additiveBlendState.Get();
			deviceContext->OMSetBlendState(blend, nullptr, 0xFFFFFFFF);
			state.blend = effect.blend;
		}
		if (!state.bound || state.source != source.view.Get())
		{
			deviceContext->PSSetShaderResources(0, 1, source.view.GetAddressOf());
			state.source = source.view.Get();
		}
		state.bound = true;
		deviceContext->Draw(3, 0);
		return true;
	}

	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> D3D11Backend::createTextureView(
		const std::uint8_t* pixels, UINT width, UINT height)
	{
		D3D11_TEXTURE2D_DESC textureDesc{};
		textureDesc.Width = width;
		textureDesc.Height = height;
		textureDesc.MipLevels = 1;
		textureDesc.ArraySize = 1;
		textureDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		textureDesc.SampleDesc.Count = 1;
		textureDesc.Usage = D3D11_USAGE_IMMUTABLE;
		textureDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

		D3D11_SUBRESOURCE_DATA initialData{};
		initialData.pSysMem = pixels;
		initialData.SysMemPitch = width * 4;

		Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
		if (FAILED(device->CreateTexture2D(&textureDesc, &initialData, texture.GetAddressOf())))
			return {};

		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
		if (FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, view.GetAddressOf())))
			return {};

		return view;
	}

	bool D3D11Backend::createVertexBuffer(UINT capacity)
	{
		D3D11_BUFFER_DESC desc{};
		desc.ByteWidth = capacity * static_cast<UINT>(sizeof(Vertex));
		desc.Usage = D3D11_USAGE_DYNAMIC;
		desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

		Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;
		if (FAILED(device->CreateBuffer(&desc, nullptr, buffer.GetAddressOf())))
			return false;

		vertexBuffer = std::move(buffer);
		vertexCapacity = capacity;
		return true;
	}

	bool D3D11Backend::createIndexBuffer(UINT capacity)
	{
		D3D11_BUFFER_DESC desc{};
		desc.ByteWidth = capacity * static_cast<UINT>(sizeof(Index));
		desc.Usage = D3D11_USAGE_DYNAMIC;
		desc.BindFlags = D3D11_BIND_INDEX_BUFFER;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

		Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;
		if (FAILED(device->CreateBuffer(&desc, nullptr, buffer.GetAddressOf())))
			return false;

		indexBuffer = std::move(buffer);
		indexCapacity = capacity;
		return true;
	}

	bool D3D11Backend::updateVertexBuffer(const std::vector<Vertex>& vertices)
	{
		const UINT count = static_cast<UINT>(vertices.size());
		if (count > vertexCapacity && !createVertexBuffer(growCapacity(vertexCapacity, count)))
			return false;

		D3D11_MAPPED_SUBRESOURCE mapped{};
		if (FAILED(deviceContext->Map(vertexBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
			return false;

		std::memcpy(mapped.pData, vertices.data(), count * sizeof(Vertex));
		deviceContext->Unmap(vertexBuffer.Get(), 0);
		return true;
	}

	bool D3D11Backend::updateIndexBuffer(const std::vector<Index>& indices)
	{
		const UINT count = static_cast<UINT>(indices.size());
		if (count > indexCapacity && !createIndexBuffer(growCapacity(indexCapacity, count)))
			return false;

		D3D11_MAPPED_SUBRESOURCE mapped{};
		if (FAILED(deviceContext->Map(indexBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
			return false;

		std::memcpy(mapped.pData, indices.data(), count * sizeof(Index));
		deviceContext->Unmap(indexBuffer.Get(), 0);
		return true;
	}

	bool D3D11Backend::updateProjection(Vec2 displaySize)
	{
		if (displaySize.x <= 0.0f || displaySize.y <= 0.0f)
			return false;

		if (displaySize == projectionSize)
			return true;

		const float projection[16] =
		{
			2.0f / displaySize.x, 0.0f, 0.0f, 0.0f,
			0.0f, -2.0f / displaySize.y, 0.0f, 0.0f,
			0.0f, 0.0f, -1.0f, 0.0f,
			-1.0f, 1.0f, 0.0f, 1.0f
		};

		D3D11_MAPPED_SUBRESOURCE mapped{};
		if (FAILED(deviceContext->Map(constantBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
			return false;

		std::memcpy(mapped.pData, projection, sizeof(projection));
		deviceContext->Unmap(constantBuffer.Get(), 0);
		if (deviceContext->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE)
			projectionSize = displaySize;
		return true;
	}

	constexpr char kShaderSource[] = R"(
			cbuffer ProjectionBuffer : register(b0)
			{
				float4x4 projection;
			};

			struct VSInput
			{
				float2 position : POSITION;
				float2 uv : TEXCOORD0;
				float4 color : COLOR0;
			};

			struct PSInput
			{
				float4 position : SV_POSITION;
				float2 uv : TEXCOORD0;
				float4 color : COLOR0;
			};

			PSInput vsMain(VSInput input)
			{
				PSInput output;
				output.position = mul(projection, float4(input.position, 0.0f, 1.0f));
				output.uv = input.uv;
				output.color = input.color;
				return output;
			}

			Texture2D texture0 : register(t0);
			SamplerState sampler0 : register(s0);

			float4 psMain(PSInput input) : SV_TARGET
			{
				return input.color * texture0.Sample(sampler0, input.uv);
			}

			float4 psTarget(PSInput input) : SV_TARGET
			{
				float4 color = input.color * texture0.Sample(sampler0, input.uv);
				return float4(color.rgb * input.color.a, color.a);
			}

			cbuffer EffectBuffer : register(b1)
			{
				float4 uvRect;
				float4 tint;
				uint mode;
				uint premultiplied;
			};

			struct EffectInput
			{
				float4 position : SV_POSITION;
				float2 uv : TEXCOORD0;
			};

			EffectInput vsEffect(uint id : SV_VertexID)
			{
				EffectInput output;
				output.uv = float2((id << 1) & 2, id & 2);
				output.position = float4(output.uv * float2(2, -2) + float2(-1, 1), 0, 1);
				return output;
			}

			float4 psEffect(EffectInput input) : SV_TARGET
			{
				float4 color = texture0.Sample(sampler0, uvRect.xy + input.uv * uvRect.zw);
				if (!premultiplied)
					color.rgb *= color.a;
				if (mode == 1)
					color.rgb = color.aaa;
				else if (mode == 2)
					color.rgb = dot(color.rgb, float3(0.2126, 0.7152, 0.0722));
				return float4(color.rgb * tint.rgb, color.a) * tint.a;
			}
			)";

	static bool compileShader(const char* entry, const char* profile, ID3DBlob** output)
	{
		Microsoft::WRL::ComPtr<ID3DBlob> errors;
		if (SUCCEEDED(D3DCompile(kShaderSource, sizeof(kShaderSource) - 1, nullptr, nullptr, nullptr,
			entry, profile, 0, 0, output, errors.GetAddressOf())))
			return true;
		if (errors)
			OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
		return false;
	}

	bool D3D11Backend::createTargetPipeline()
	{
		D3D11_BLEND_DESC desc{};
		blendState->GetDesc(&desc);
		desc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
		Microsoft::WRL::ComPtr<ID3DBlob> shader;
		return compileShader("psTarget", "ps_5_0", shader.GetAddressOf())
			&& SUCCEEDED(device->CreateBlendState(&desc, targetBlendState.ReleaseAndGetAddressOf()))
			&& SUCCEEDED(device->CreatePixelShader(shader->GetBufferPointer(), shader->GetBufferSize(),
				nullptr, targetShader.GetAddressOf()));
	}

	bool D3D11Backend::createEffectPipeline()
	{
		if (!targetShader && !createTargetPipeline())
			return false;
		Microsoft::WRL::ComPtr<ID3DBlob> vs;
		Microsoft::WRL::ComPtr<ID3DBlob> ps;
		if (!compileShader("vsEffect", "vs_5_0", vs.GetAddressOf()) ||
			!compileShader("psEffect", "ps_5_0", ps.GetAddressOf()))
			return false;

		D3D11_BLEND_DESC blend{};
		targetBlendState->GetDesc(&blend);
		blend.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
		D3D11_BUFFER_DESC buffer{};
		buffer.ByteWidth = sizeof(EffectConstants);
		buffer.Usage = D3D11_USAGE_DYNAMIC;
		buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		buffer.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		return SUCCEEDED(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr,
				effectVertexShader.ReleaseAndGetAddressOf()))
			&& SUCCEEDED(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr,
				effectPixelShader.ReleaseAndGetAddressOf()))
			&& SUCCEEDED(device->CreateBlendState(&blend, additiveBlendState.ReleaseAndGetAddressOf()))
			&& SUCCEEDED(device->CreateBuffer(&buffer, nullptr, effectConstants.GetAddressOf()));
	}

	bool D3D11Backend::createDeviceObjects()
	{
		Microsoft::WRL::ComPtr<ID3DBlob> vertexBlob;
		Microsoft::WRL::ComPtr<ID3DBlob> pixelBlob;
		if (!compileShader("vsMain", "vs_5_0", vertexBlob.GetAddressOf()) ||
			!compileShader("psMain", "ps_5_0", pixelBlob.GetAddressOf()))
			return false;

		if (FAILED(device->CreateVertexShader(
			vertexBlob->GetBufferPointer(),
			vertexBlob->GetBufferSize(),
			nullptr,
			vertexShader.GetAddressOf())))
			return false;

		if (FAILED(device->CreatePixelShader(
			pixelBlob->GetBufferPointer(),
			pixelBlob->GetBufferSize(),
			nullptr,
			pixelShader.GetAddressOf())))
			return false;

		if (FAILED(device->CreateInputLayout(
			kInputElements,
			_countof(kInputElements),
			vertexBlob->GetBufferPointer(),
			vertexBlob->GetBufferSize(),
			inputLayout.GetAddressOf())))
			return false;

		D3D11_BUFFER_DESC bufferDesc{};
		bufferDesc.ByteWidth = sizeof(float) * 16;
		bufferDesc.Usage = D3D11_USAGE_DYNAMIC;
		bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		bufferDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

		if (FAILED(device->CreateBuffer(&bufferDesc, nullptr, constantBuffer.GetAddressOf())))
			return false;

		const std::uint8_t whitePixel[4] = { 255, 255, 255, 255 };
		whiteTexture = createTextureView(whitePixel, 1, 1);
		if (!whiteTexture)
			return false;

		D3D11_SAMPLER_DESC samplerDesc{};
		samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
		samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
		samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
		samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;

		if (FAILED(device->CreateSamplerState(&samplerDesc, samplerState.GetAddressOf())))
			return false;

		D3D11_RASTERIZER_DESC rasterizerDesc{};
		rasterizerDesc.FillMode = D3D11_FILL_SOLID;
		rasterizerDesc.CullMode = D3D11_CULL_NONE;
		rasterizerDesc.ScissorEnable = TRUE;

		if (FAILED(device->CreateRasterizerState(&rasterizerDesc, rasterizerState.GetAddressOf())))
			return false;

		D3D11_BLEND_DESC blendDesc{};
		auto& target = blendDesc.RenderTarget[0];
		target.BlendEnable = TRUE;
		target.SrcBlend = D3D11_BLEND_SRC_ALPHA;
		target.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
		target.BlendOp = D3D11_BLEND_OP_ADD;
		target.SrcBlendAlpha = D3D11_BLEND_ONE;
		target.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
		target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
		target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

		if (FAILED(device->CreateBlendState(&blendDesc, blendState.GetAddressOf())))
			return false;

		D3D11_DEPTH_STENCIL_DESC depthDesc{};
		depthDesc.DepthEnable = FALSE;
		depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
		depthDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;

		if (FAILED(device->CreateDepthStencilState(&depthDesc, depthStencilState.GetAddressOf())))
			return false;

		if (!createVertexBuffer(1024) || !createIndexBuffer(1024))
			return false;

		return true;
	}
}