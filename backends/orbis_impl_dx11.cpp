#include "orbis_impl_dx11.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <optional>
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
			Vec2 step;
			Vec2 maskSize;
			float maskRadius;
			float padding;
		};

		constexpr UINT kMaxPairs = 12;
		constexpr float kMaxSigma = kMaxPairs * 2.0f / 3.0f;
		constexpr UINT kBlurSlot = 2;
		constexpr UINT kGlassSlot = 3;

		struct GlassConstants
		{
			Rect bounds;
			Vec2 origin;
			Vec2 inverseSize;
			Vec2 limit;
			float rounding;
			float refraction;
			float opacity;
			float highlight;
			float edgeWidth;
			float blur;
			Vec2 light;
			Vec2 padding;
		};
		static_assert(sizeof(GlassConstants) == 80);

		struct BlurKernel
		{
			float center;
			UINT count;
			UINT padding[2];
			struct Pair
			{
				float offset;
				float weight;
				float first;
				float second;
			} pairs[kMaxPairs];
		};

		static_assert(sizeof(BlurKernel) == 208);
		static_assert(sizeof(EffectConstants) == 64);
		constexpr UINT kEffectSlot = 1;

		bool isBlur(Effect effect) noexcept
		{
			return effect == Effect::blurHorizontal || effect == Effect::blurVertical;
		}

		bool validEffect(const EffectCommand& effect)
		{
			const auto& rect = effect.destination;
			const bool full = rect.x == 0 && rect.y == 0 && rect.width == 0 && rect.height == 0;
			return effect.effect <= Effect::blurVertical && effect.blend <= EffectBlend::additive
				&& effect.rounding >= 0 && std::isfinite(effect.rounding)
				&& (!isBlur(effect.effect) || (effect.sigma >= 0 && effect.sigma <= kMaxSigma))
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

		bool compactIndices(const DrawData& data)
		{
			return data.vertices.size() <= UINT16_MAX;
		}

		size_t indexBytes(const DrawData& data)
		{
			return data.indices.size() * (compactIndices(data) ? sizeof(std::uint16_t) : sizeof(Index));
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
		D3D11_VIEWPORT viewport{};
		Vec2 size{};
		ID3D11ShaderResourceView* source = nullptr;
		EffectBlend blend = EffectBlend::over;
		bool bound = false;
		bool blur = false;
	};

	D3D11Backend::D3D11Backend(ID3D11Device* device, ID3D11DeviceContext* deviceContext)
		: device(device)
		, deviceContext(deviceContext)
	{
		if (this->device.Get() && this->deviceContext.Get())
		{
			this->deviceContext.As(&context1);
			createDeviceObjects();
		}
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

	void D3D11Backend::beginFrameStats() noexcept
	{
		stats = {};
		collectingStats = true;
	}

	FrameStats D3D11Backend::endFrameStats() noexcept
	{
		collectingStats = false;
		return stats;
	}

	bool D3D11Backend::prepare(const DrawData& data)
	{
		if (!valid() || data.vertices.empty() || data.indices.empty() || data.commands.empty() ||
			!updateProjection(data.displaySize) || !updateVertexBuffer(data.vertices) || !updateIndexBuffer(data))
			return false;
		if (collectingStats)
			stats.uploadBytes += data.vertices.size() * sizeof(Vertex) + indexBytes(data);
		return true;
	}

	void D3D11Backend::drawFinalPass(const DrawData& data)
	{
		if (prepare(data))
		{
			bindCommonState();
			submit(data);
		}
	}

	static void setTargets(ID3D11DeviceContext* dc, UINT count, ID3D11RenderTargetView* const* targets,
		ID3D11DepthStencilView* depth)
	{
		dc->OMSetRenderTargetsAndUnorderedAccessViews(count, targets, depth, count,
			D3D11_KEEP_UNORDERED_ACCESS_VIEWS, nullptr, nullptr);
	}

	void D3D11Backend::bindTarget(ID3D11RenderTargetView* target)
	{
		ID3D11ShaderResourceView* empty = nullptr;
		deviceContext->PSSetShaderResources(0, 1, &empty);
		setTargets(deviceContext.Get(), 1, &target, nullptr);
	}

	struct ShaderInstances
	{
		ID3D11ClassInstance* values[D3D11_SHADER_MAX_INTERFACES];
		UINT count = D3D11_SHADER_MAX_INTERFACES;

		~ShaderInstances()
		{
			for (UINT i = 0; i < count; ++i)
				if (values[i])
					values[i]->Release();
		}
	};

	template<typename Submit>
	bool D3D11Backend::withState(bool targets, bool effects, bool blur, Submit&& render)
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

		ShaderInstances vs, gs, hs, ds, ps;
		Microsoft::WRL::ComPtr<ID3D11VertexShader> oldVertexShader;
		deviceContext->VSGetShader(oldVertexShader.GetAddressOf(), vs.values, &vs.count);
		Microsoft::WRL::ComPtr<ID3D11Buffer> oldVSConstantBuffer;
		UINT vsStart, vsLength;
		if (context1)
			context1->VSGetConstantBuffers1(0, 1, oldVSConstantBuffer.GetAddressOf(), &vsStart, &vsLength);
		else
			deviceContext->VSGetConstantBuffers(0, 1, oldVSConstantBuffer.GetAddressOf());

		Microsoft::WRL::ComPtr<ID3D11GeometryShader> oldGeometryShader;
		deviceContext->GSGetShader(oldGeometryShader.GetAddressOf(), gs.values, &gs.count);
		Microsoft::WRL::ComPtr<ID3D11HullShader> oldHullShader;
		deviceContext->HSGetShader(oldHullShader.GetAddressOf(), hs.values, &hs.count);
		Microsoft::WRL::ComPtr<ID3D11DomainShader> oldDomainShader;
		deviceContext->DSGetShader(oldDomainShader.GetAddressOf(), ds.values, &ds.count);

		Microsoft::WRL::ComPtr<ID3D11PixelShader> oldPixelShader;
		deviceContext->PSGetShader(oldPixelShader.GetAddressOf(), ps.values, &ps.count);
		Microsoft::WRL::ComPtr<ID3D11SamplerState> oldPSSampler;
		deviceContext->PSGetSamplers(0, 1, oldPSSampler.GetAddressOf());
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> oldPSResource;
		deviceContext->PSGetShaderResources(0, 1, oldPSResource.GetAddressOf());

		constexpr UINT maxTargets = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;
		std::array<ID3D11RenderTargetView*, maxTargets> oldTargets{};
		Microsoft::WRL::ComPtr<ID3D11DepthStencilView> oldDepth;
		Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> oldUav;
		if (targets)
		{
			deviceContext->OMGetRenderTargets(maxTargets, oldTargets.data(), oldDepth.GetAddressOf());
			if (!oldTargets[0])
				deviceContext->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, 1, oldUav.GetAddressOf());
		}
		ID3D11Buffer* psBuffers[2]{};
		UINT starts[2], lengths[2];
		const UINT slots = blur ? 2 : 1;
		if (effects)
		{
			if (context1)
				context1->PSGetConstantBuffers1(kEffectSlot, slots, psBuffers, starts, lengths);
			else
				deviceContext->PSGetConstantBuffers(kEffectSlot, slots, psBuffers);
		}

		const bool success = render(oldTargets[0]);

		if (effects)
		{
			if (context1)
				context1->PSSetConstantBuffers1(kEffectSlot, slots, psBuffers, starts, lengths);
			else
				deviceContext->PSSetConstantBuffers(kEffectSlot, slots, psBuffers);
			for (auto* buffer : psBuffers)
				if (buffer)
					buffer->Release();
		}
		if (targets)
		{
			UINT count = maxTargets;
			while (count && !oldTargets[count - 1])
				--count;
			if (oldUav)
				deviceContext->OMSetRenderTargetsAndUnorderedAccessViews(0, nullptr, oldDepth.Get(), 0, 1,
					oldUav.GetAddressOf(), nullptr);
			else
				setTargets(deviceContext.Get(), count, oldTargets.data(), oldDepth.Get());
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
		deviceContext->VSSetShader(oldVertexShader.Get(), vs.values, vs.count);
		ID3D11Buffer* oldVSConstantBufferPtr = oldVSConstantBuffer.Get();
		if (context1)
			context1->VSSetConstantBuffers1(0, 1, &oldVSConstantBufferPtr, &vsStart, &vsLength);
		else
			deviceContext->VSSetConstantBuffers(0, 1, &oldVSConstantBufferPtr);
		deviceContext->GSSetShader(oldGeometryShader.Get(), gs.values, gs.count);
		deviceContext->HSSetShader(oldHullShader.Get(), hs.values, hs.count);
		deviceContext->DSSetShader(oldDomainShader.Get(), ds.values, ds.count);
		deviceContext->PSSetShader(oldPixelShader.Get(), ps.values, ps.count);
		ID3D11SamplerState* oldPSSamplerPtr = oldPSSampler.Get();
		deviceContext->PSSetSamplers(0, 1, &oldPSSamplerPtr);
		ID3D11ShaderResourceView* oldPSResourcePtr = oldPSResource.Get();
		deviceContext->PSSetShaderResources(0, 1, &oldPSResourcePtr);
		return success;
	}

	void D3D11Backend::draw(const DrawData& data)
	{
		if (prepare(data))
			withState(false, false, false, [&](ID3D11RenderTargetView*)
			{
				bindCommonState();
				submit(data);
				return true;
			});
	}

	struct D3D11Backend::BackdropSource
	{
		ID3D11DeviceContext* context;
		ID3D11DeviceContext1* context1;
		UINT starts[2], lengths[2];
		ID3D11RenderTargetView* targets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
		UINT count = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;
		Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depth;
		Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
		ID3D11Buffer* buffers[2]{};
		ID3D11Buffer* boundKernel = nullptr;
		bool constantsBound = false;
		bool captureBound = false;
		D3D11_TEXTURE2D_DESC desc{};

		BackdropSource(ID3D11DeviceContext* dc, ID3D11DeviceContext1* dc1) : context(dc), context1(dc1)
		{
			context->OMGetRenderTargets(count, targets, depth.GetAddressOf());
			while (count && !targets[count - 1])
				--count;
			if (context1)
				context1->PSGetConstantBuffers1(kBlurSlot, 2, buffers, starts, lengths);
			else
				context->PSGetConstantBuffers(kBlurSlot, 2, buffers);
			if (!targets[0])
				return;
			Microsoft::WRL::ComPtr<ID3D11Resource> resource;
			targets[0]->GetResource(resource.GetAddressOf());
			if (FAILED(resource.As(&texture)))
				return;
			texture->GetDesc(&desc);
			if (desc.SampleDesc.Count != 1 || desc.ArraySize != 1 || desc.MipLevels != 1 ||
				(desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM && desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM))
				texture.Reset();
		}

		~BackdropSource()
		{
			if (constantsBound && context1)
				context1->PSSetConstantBuffers1(kBlurSlot, 2, buffers, starts, lengths);
			else if (constantsBound)
				context->PSSetConstantBuffers(kBlurSlot, 2, buffers);
			for (auto* buffer : buffers)
				if (buffer)
					buffer->Release();
			for (auto* target : targets)
				if (target)
					target->Release();
		}
	};

	void D3D11Backend::bindCommonState()
	{
		deviceContext->RSSetState(rasterizerState.Get());
		deviceContext->OMSetDepthStencilState(depthStencilState.Get(), 0);
		deviceContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		deviceContext->GSSetShader(nullptr, nullptr, 0);
		deviceContext->HSSetShader(nullptr, nullptr, 0);
		deviceContext->DSSetShader(nullptr, nullptr, 0);
		deviceContext->PSSetSamplers(0, 1, samplerState.GetAddressOf());
	}

	void D3D11Backend::submit(const DrawData& data, bool reuseGeometry)
	{
		if (collectingStats)
		{
			stats.vertices += data.vertices.size();
			stats.indices += data.indices.size();
			stats.commands += data.commands.size();
		}
		const D3D11_VIEWPORT viewport{ 0.0f, 0.0f, data.displaySize.x, data.displaySize.y, 0.0f, 1.0f };
		if (!reuseGeometry)
		{
			const UINT stride = sizeof(Vertex);
			const UINT offset = 0;
			deviceContext->RSSetViewports(1, &viewport);
			deviceContext->IASetInputLayout(inputLayout.Get());
			deviceContext->IASetVertexBuffers(0, 1, vertexBuffer.GetAddressOf(), &stride, &offset);
			deviceContext->IASetIndexBuffer(indexBuffer.Get(), compactIndices(data) ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, 0);
			deviceContext->VSSetShader(vertexShader.Get(), nullptr, 0);
			deviceContext->VSSetConstantBuffers(0, 1, constantBuffer.GetAddressOf());
		}

		const LONG width = static_cast<LONG>(data.displaySize.x);
		const LONG height = static_cast<LONG>(data.displaySize.y);
		D3D11_RECT lastScissor{};
		ID3D11ShaderResourceView* lastView = nullptr;
		ID3D11PixelShader* lastShader = nullptr;
		ID3D11BlendState* lastBlend = nullptr;
		bool hasScissor = false;
		std::optional<BackdropSource> backdrop;

		for (const DrawCommand& command : batches.empty() ? data.commands : batches)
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

			if (command.backdrop && command.backdrop <= data.backdrops.size())
			{
				const auto& glass = data.backdrops[command.backdrop - 1];
				if (!backdrop && deviceContext->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE)
					backdrop.emplace(deviceContext.Get(), context1.Get());
				if (backdrop && backdrop->texture && drawGlass(*backdrop, glass, command, viewport, scissor))
				{
					lastView = nullptr;
					lastScissor = scissor;
					hasScissor = true;
					lastShader = glassShader.Get();
					lastBlend = targetBlendState.Get();
					continue;
				}
				if (glass.style.opacity == 0)
					continue;
			}

			ID3D11ShaderResourceView* view = whiteTexture.Get();
			bool isTarget = false;
			if (const auto* texture = findTexture(command.textureId))
			{
				view = texture->view.Get();
				isTarget = texture->target != nullptr;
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
				auto* shader = isTarget ? targetShader.Get() : pixelShader.Get();
				auto* blend = isTarget ? targetBlendState.Get() : blendState.Get();
				if (lastShader != shader)
				{
					deviceContext->PSSetShader(shader, nullptr, 0);
					lastShader = shader;
				}
				if (lastBlend != blend)
				{
					deviceContext->OMSetBlendState(blend, nullptr, 0xFFFFFFFF);
					lastBlend = blend;
				}
				if (backdrop)
					backdrop->captureBound = false;
				deviceContext->PSSetShaderResources(0, 1, &view);
				lastView = view;
			}

			deviceContext->DrawIndexed(command.indexCount, command.indexOffset, 0);
			if (collectingStats)
				++stats.drawCalls;
		}
	}

	bool D3D11Backend::drawGlass(BackdropSource& source, const Backdrop& glass, const DrawCommand& command,
		const D3D11_VIEWPORT& viewport, const D3D11_RECT& scissor)
	{
		const auto& style = glass.style;
		if (!(style.blur >= 0 && style.blur <= 8 && style.refraction >= 0 && style.refraction <= 32))
			return false;
		const Rect& bounds = glass.bounds;
		const float radius = std::ceil(style.blur * 3);
		const float margin = std::ceil(style.refraction) + 0.5f;
		const float padding = radius + margin;
		const Rect clip{ float(scissor.left), float(scissor.top), float(scissor.right - scissor.left),
			float(scissor.bottom - scissor.top) };
		const Rect visible = bounds.intersect(clip);
		if (visible.width <= 0 || visible.height <= 0)
			return false;
		const UINT x = static_cast<UINT>(std::max(0.0f, std::floor(visible.x - padding)));
		const UINT y = static_cast<UINT>(std::max(0.0f, std::floor(visible.y - padding)));
		const UINT right = static_cast<UINT>(std::min(float(source.desc.Width), std::ceil(visible.right() + padding)));
		const UINT bottom = static_cast<UINT>(std::min(float(source.desc.Height), std::ceil(visible.bottom() + padding)));
		if (right <= x || bottom <= y)
			return false;
		const UINT width = right - x;
		const UINT height = bottom - y;
		if (!glassConstants && !createGlassPipeline())
			return false;
		const bool blur = style.blur > 0;
		if (blur && (kernelSigma != style.blur && !updateBlurKernel(style.blur)))
			return false;

		auto& copy = captures[source.desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM];
		if (copy.width < width || copy.height < height)
		{
			Capture next;
			next.width = std::max(copy.width, (width + 63) & ~63u);
			next.height = std::max(copy.height, (height + 63) & ~63u);
			D3D11_TEXTURE2D_DESC desc{};
			desc.Width = next.width;
			desc.Height = next.height;
			desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
			desc.Format = source.desc.Format;
			desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			if (FAILED(device->CreateTexture2D(&desc, nullptr, next.texture.GetAddressOf())) ||
				FAILED(device->CreateShaderResourceView(next.texture.Get(), nullptr, next.view.GetAddressOf())))
				return false;
			copy = std::move(next);
		}
		auto& glassScratch = copy.scratch;
		if (blur && (glassScratch.width != copy.width || glassScratch.height != copy.height) &&
			!allocateTarget(glassScratch, copy.width, copy.height))
			return false;

		const Vec2 inverse{ 1.0f / copy.width, 1.0f / copy.height };
		const GlassConstants constants{ bounds, { float(x), float(y) }, inverse,
			{ (width - 0.5f) * inverse.x, (height - 0.5f) * inverse.y }, glass.rounding, style.refraction,
			style.opacity, style.highlight, std::clamp(glass.rounding, 2.0f, 20.0f), style.blur, glass.light, {} };
		D3D11_MAPPED_SUBRESOURCE mapped{};
		if (FAILED(deviceContext->Map(glassConstants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
			return false;
		std::memcpy(mapped.pData, &constants, sizeof(constants));
		deviceContext->Unmap(glassConstants.Get(), 0);

		if (source.captureBound)
		{
			ID3D11ShaderResourceView* empty = nullptr;
			deviceContext->PSSetShaderResources(0, 1, &empty);
		}
		source.captureBound = !blur;
		const D3D11_BOX region{ x, y, 0, right, bottom, 1 };
		deviceContext->CopySubresourceRegion(copy.texture.Get(), 0, 0, 0, 0, source.texture.Get(), 0, &region);
		if (collectingStats)
		{
			++stats.backdropCopies;
			stats.backdropPixels += std::uint64_t(width) * height;
		}
		if (!source.constantsBound || source.boundKernel != blurKernel.Get())
		{
			ID3D11Buffer* buffers[]{ blurKernel.Get(), glassConstants.Get() };
			deviceContext->PSSetConstantBuffers(kBlurSlot, 2, buffers);
			source.boundKernel = blurKernel.Get();
			source.constantsBound = true;
		}
		deviceContext->PSSetShaderResources(0, 1, copy.view.GetAddressOf());
		if (blur)
		{
			const D3D11_VIEWPORT area{ 0, 0, float(width), float(height), 0, 1 };
			const LONG leftEdge = std::max(0L, LONG(std::floor(visible.x - margin)) - LONG(x));
			const LONG rightEdge = std::min(LONG(width), LONG(std::ceil(visible.right() + margin)) - LONG(x));
			const D3D11_RECT crop{ leftEdge, 0, rightEdge, LONG(height) };
			setTargets(deviceContext.Get(), 1, glassScratch.target.GetAddressOf(), nullptr);
			deviceContext->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
			deviceContext->RSSetViewports(1, &area);
			deviceContext->RSSetScissorRects(1, &crop);
			deviceContext->IASetInputLayout(nullptr);
			deviceContext->VSSetShader(effectVertexShader.Get(), nullptr, 0);
			deviceContext->PSSetShader(glassBlurShader.Get(), nullptr, 0);
			deviceContext->Draw(3, 0);
			if (collectingStats)
				++stats.drawCalls;
			setTargets(deviceContext.Get(), source.count, source.targets, source.depth.Get());
			deviceContext->RSSetViewports(1, &viewport);
			deviceContext->IASetInputLayout(inputLayout.Get());
			deviceContext->VSSetShader(vertexShader.Get(), nullptr, 0);
			deviceContext->PSSetShaderResources(0, 1, glassScratch.view.GetAddressOf());
		}
		deviceContext->RSSetScissorRects(1, &scissor);
		deviceContext->OMSetBlendState(targetBlendState.Get(), nullptr, 0xFFFFFFFF);
		deviceContext->PSSetShader(glassShader.Get(), nullptr, 0);
		deviceContext->DrawIndexed(command.indexCount, command.indexOffset, 0);
		if (collectingStats)
			++stats.drawCalls;
		return true;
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

		return storeTexture({ std::move(view), {}, image.width, image.height });
	}

	static constexpr std::uintptr_t generationStep = std::uintptr_t{ 1 } << (sizeof(std::uintptr_t) * 4);

	static constexpr UINT textureIndex(std::uintptr_t id) noexcept
	{
		return static_cast<UINT>(id & (generationStep - 1)) - 1;
	}

	Texture D3D11Backend::storeTexture(TextureSlot slot)
	{
		if (freeTexture)
		{
			auto& entry = textures[freeTexture - 1];
			freeTexture = entry.nextFree;
			slot.id = entry.id + generationStep;
			entry = std::move(slot);
			return { entry.id, entry.width, entry.height };
		}
		if (textures.size() >= generationStep - 1)
			return {};
		slot.id = textures.size() + 1;
		const Texture result{ slot.id, slot.width, slot.height };
		textures.push_back(std::move(slot));
		return result;
	}

	D3D11Backend::TextureSlot* D3D11Backend::findTexture(std::uintptr_t id) noexcept
	{
		const UINT index = textureIndex(id);
		if (index >= textures.size())
			return nullptr;
		auto& slot = textures[index];
		return slot.id == id && slot.view ? &slot : nullptr;
	}

	void D3D11Backend::destroyTexture(Texture texture)
	{
		auto* slot = findTexture(texture.id);
		if (!slot)
			return;
		slot->view.Reset();
		slot->target.Reset();
		if (slot->id <= UINTPTR_MAX - generationStep)
		{
			slot->nextFree = freeTexture;
			freeTexture = textureIndex(texture.id) + 1;
		}
	}

	D3D11Backend::TextureSlot* D3D11Backend::renderTarget(Texture texture) noexcept
	{
		auto* slot = findTexture(texture.id);
		return slot && slot->target ? slot : nullptr;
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
		next.id = slot.id;
		slot = std::move(next);
		return true;
	}

	Texture D3D11Backend::createRenderTarget(UINT width, UINT height)
	{
		TextureSlot slot;
		if (!allocateTarget(slot, width, height))
			return {};
		return storeTexture(std::move(slot));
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

	bool D3D11Backend::gaussianBlur(Texture source, Texture scratch, Texture destination, float sigma)
	{
		if (source.width != destination.width || source.height != destination.height)
			return false;
		if (sigma == 0)
		{
			if (source.id == destination.id)
			{
				const auto* slot = renderTarget(source);
				return slot && slot->width == source.width && slot->height == source.height;
			}
			const RenderCommand copy[]{
				RenderPass{ destination, PassLoad::preserve },
				EffectCommand{ source, Effect::composite, EffectBlend::replace }
			};
			return execute(copy);
		}
		if (scratch.width != source.width || scratch.height != source.height)
			return false;
		const RenderCommand commands[]{
			RenderPass{ scratch, PassLoad::preserve },
			EffectCommand{ .source = source, .effect = Effect::blurHorizontal, .blend = EffectBlend::replace, .sigma = sigma },
			RenderPass{ destination, PassLoad::preserve },
			EffectCommand{ .source = scratch, .effect = Effect::blurVertical, .blend = EffectBlend::replace, .sigma = sigma }
		};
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
		bool blur = false;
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
				const auto* slot = findTexture(source);
				if (!slot || source == destination || !validEffect(*effect) ||
					effect->source.width != slot->width || effect->source.height != slot->height)
					return false;
				effects = true;
				blur |= isBlur(effect->effect) && effect->sigma > 0;
			}
			else
			{
				const auto& data = std::get<std::reference_wrapper<const DrawData>>(command).get();
				if (data.displaySize != size || (!data.commands.empty() && (data.vertices.empty() || data.indices.empty())))
					return false;
				geometry |= !data.commands.empty();
				for (const auto& draw : data.commands)
				{
					if (draw.backdrop > data.backdrops.size() || draw.indexOffset > data.indices.size() ||
						draw.indexCount > data.indices.size() - draw.indexOffset)
						return false;
					if (draw.textureId && (draw.textureId == destination || !findTexture(draw.textureId)))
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
					clearTarget(deviceContext.Get(), textures[textureIndex(pass->target.id)].target.Get(), pass->clear);
			}
			return true;
		}
		if (effects && !effectConstants && !createEffectPipeline())
			return false;
		if (blur && !blurKernel && !createBlurPipeline())
			return false;

		return withState(true, effects, blur, [&](ID3D11RenderTargetView* target)
		{
			if (output && !target)
				return false;
			if (geometry || effects)
				bindCommonState();
			return runPasses(commands, target);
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
				const auto& slot = textures[textureIndex(pass->target.id)];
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
				submit(data, uploaded == &data && !state.bound);
				uploaded = &data;
				state.bound = false;
			}
		}
		return true;
	}

	bool D3D11Backend::submitEffect(const EffectCommand& effect, Vec2 size, EffectState& state)
	{
		const auto& source = textures[textureIndex(effect.source.id)];
		const bool blur = isBlur(effect.effect) && effect.sigma > 0;
		EffectConstants constants{ effect.uv, effect.tint, static_cast<UINT>(effect.effect),
			source.target ? 1u : 0u, {}, {}, 0, 0 };
		const auto& rect = effect.destination;
		const D3D11_VIEWPORT viewport{ rect.x, rect.y, rect.width ? rect.width : size.x,
			rect.height ? rect.height : size.y, 0, 1 };
		if (effect.rounding > 0)
		{
			constants.maskSize = { viewport.Width, viewport.Height };
			constants.maskRadius = std::min(effect.rounding, 0.5f * std::min(viewport.Width, viewport.Height));
		}
		const bool kernelChanged = blur && kernelSigma != effect.sigma;
		if (blur)
		{
			if (kernelChanged && !updateBlurKernel(effect.sigma))
				return false;
			if (effect.effect == Effect::blurHorizontal)
				constants.step.x = 1.0f / source.width;
			else
				constants.step.y = 1.0f / source.height;
		}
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
			deviceContext->VSSetShader(effectVertexShader.Get(), nullptr, 0);
			deviceContext->PSSetConstantBuffers(kEffectSlot, 1, effectConstants.GetAddressOf());
		}
		if (!state.bound || blur != state.blur)
			deviceContext->PSSetShader(blur ? blurShader.Get() : effectPixelShader.Get(), nullptr, 0);
		if (blur && (!state.bound || !state.blur || kernelChanged))
			deviceContext->PSSetConstantBuffers(kBlurSlot, 1, blurKernel.GetAddressOf());
		state.blur = blur;
		if (!state.bound || std::memcmp(&viewport, &state.viewport, sizeof(viewport)) != 0)
		{
			deviceContext->RSSetViewports(1, &viewport);
			state.viewport = viewport;
		}
		if (!state.bound || state.size != size)
		{
			const D3D11_RECT clip{ 0, 0, static_cast<LONG>(size.x), static_cast<LONG>(size.y) };
			deviceContext->RSSetScissorRects(1, &clip);
			state.size = size;
		}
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
		if (collectingStats)
			++stats.drawCalls;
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
		desc.ByteWidth = capacity;
		desc.Usage = D3D11_USAGE_DYNAMIC;
		desc.BindFlags = D3D11_BIND_INDEX_BUFFER;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

		Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;
		if (FAILED(device->CreateBuffer(&desc, nullptr, buffer.GetAddressOf())))
			return false;

		indexBuffer = std::move(buffer);
		indexCapacityBytes = capacity;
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

	static bool canBatch(const DrawData& data, const DrawCommand& batch, const DrawCommand& next)
	{
		if (batch.backdrop || next.backdrop || batch.textureId != next.textureId)
			return false;

		const Rect outer = batch.clipRect;
		const Rect inner = next.clipRect;
		if (outer.x == inner.x && outer.y == inner.y && outer.width == inner.width && outer.height == inner.height)
			return true;

		if (next.indexCount > 96 || inner.x < outer.x || inner.y < outer.y ||
			inner.right() > outer.right() || inner.bottom() > outer.bottom())
			return false;

		const Index* first = data.indices.data() + next.indexOffset;
		for (Index i = 0; i < next.indexCount; ++i)
		{
			const Index index = first[i];
			if (index >= data.vertices.size() || !inner.contains(data.vertices[index].position))
				return false;
		}
		return true;
	}

	bool D3D11Backend::updateIndexBuffer(const DrawData& data)
	{
		const auto& indices = data.indices;
		const UINT count = static_cast<UINT>(indices.size());
		const auto bytes = indexBytes(data);
		if (bytes > 0x80000000u || (bytes > indexCapacityBytes &&
			!createIndexBuffer(growCapacity(indexCapacityBytes, static_cast<UINT>(bytes)))))
			return false;

		batches.clear();
		bool reorder = false;
		if (data.commands.size() > 1)
		{
			UINT offset = 0;
			for (const auto& command : data.commands)
			{
				if (!command.indexCount || command.indexCount % 3 || command.indexOffset > count ||
					command.indexCount > count - command.indexOffset || command.indexCount > count - offset)
				{
					batches.clear();
					break;
				}

				reorder |= command.indexOffset != offset;
				if (!batches.empty() && canBatch(data, batches.back(), command))
					batches.back().indexCount += command.indexCount;
				else
				{
					batches.push_back(command);
					batches.back().indexOffset = offset;
				}
				offset += command.indexCount;
			}
			if (offset != count || batches.size() == data.commands.size())
				batches.clear();
		}

		D3D11_MAPPED_SUBRESOURCE mapped{};
		if (FAILED(deviceContext->Map(indexBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
			return false;

		auto upload = [&](auto* destination)
		{
			auto copy = [&](const Index* source, UINT length)
			{
				if constexpr (sizeof(*destination) == sizeof(Index))
					std::memcpy(destination, source, length * sizeof(Index));
				else
					for (UINT i = 0; i < length; ++i)
						destination[i] = static_cast<std::uint16_t>(source[i]);
				destination += length;
			};
			if (reorder && !batches.empty())
				for (const auto& command : data.commands)
					copy(indices.data() + command.indexOffset, command.indexCount);
			else
				copy(indices.data(), count);
		};
		if (compactIndices(data))
			upload(static_cast<std::uint16_t*>(mapped.pData));
		else
			upload(static_cast<Index*>(mapped.pData));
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
				float2 texelStep;
				float2 maskSize;
				float maskRadius;
			};

			cbuffer BlurBuffer : register(b2)
			{
				float centerWeight;
				uint pairCount;
				float4 taps[12];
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

			float4 finishEffect(float4 color, float2 uv)
			{
				float alpha = tint.a;
				[branch] if (maskRadius > 0)
				{
					float2 q = maskRadius - min(uv, 1 - uv) * maskSize;
					float distanceToEdge = length(max(q, 0)) + min(max(q.x, q.y), 0) - maskRadius;
					alpha *= saturate(0.5 - distanceToEdge);
				}
				return float4(color.rgb * tint.rgb, color.a) * alpha;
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
				return finishEffect(color, input.uv);
			}

			float4 sampleStraight(float2 uv)
			{
				float4 color = texture0.SampleLevel(sampler0, uv, 0);
				return float4(color.rgb * color.a, color.a);
			}

			float4 psBlur(EffectInput input) : SV_TARGET
			{
				float2 uv = uvRect.xy + input.uv * uvRect.zw;
				float4 color;
				[branch] if (premultiplied)
				{
					color = texture0.SampleLevel(sampler0, uv, 0) * centerWeight;
					[loop] for (uint i = 0; i < pairCount; ++i)
					{
						float2 delta = texelStep * taps[i].x;
						color += (texture0.SampleLevel(sampler0, uv + delta, 0)
							+ texture0.SampleLevel(sampler0, uv - delta, 0)) * taps[i].y;
					}
				}
				else
				{
					color = sampleStraight(uv) * centerWeight;
					[loop] for (uint j = 0; j < pairCount; ++j)
					{
						float2 delta = texelStep * (2 * j + 1);
						color += (sampleStraight(uv + delta) + sampleStraight(uv - delta)) * taps[j].z;
						delta += texelStep;
						color += (sampleStraight(uv + delta) + sampleStraight(uv - delta)) * taps[j].w;
					}
				}
				return finishEffect(color, input.uv);
			}

			cbuffer GlassBuffer : register(b3)
			{
				float4 glassBounds;
				float2 origin;
				float2 inverseSize;
				float2 uvLimit;
				float rounding;
				float refraction;
				float opacity;
				float highlight;
				float edgeWidth;
				float blur;
				float2 lightDirection;
			};

			float4 backdropSample(float2 uv)
			{
				return texture0.SampleLevel(sampler0, clamp(uv, 0.5 * inverseSize, uvLimit), 0);
			}

			float4 backdropFilter(float2 uv, float2 axis)
			{
				float4 color = backdropSample(uv) * centerWeight;
				[loop] for (uint i = 0; i < pairCount; ++i)
				{
					float2 delta = axis * taps[i].x;
					color += (backdropSample(uv + delta) + backdropSample(uv - delta)) * taps[i].y;
				}
				return color;
			}

			float4 psGlassHorizontal(EffectInput input) : SV_TARGET
			{
				return backdropFilter(input.position.xy * inverseSize, float2(inverseSize.x, 0));
			}

			float4 psGlass(PSInput input) : SV_TARGET
			{
				float2 halfSize = glassBounds.zw * 0.5;
				float2 p = input.position.xy - glassBounds.xy - halfSize;
				float2 q = abs(p) - halfSize + rounding;
				float2 corner = max(q, 0);
				float len = length(corner);
				float inset = rounding - len - min(max(q.x, q.y), 0);
				float2 normal = len > 0 ? corner / max(len, 0.0001)
					: (q.x > q.y ? float2(1, 0) : float2(0, 1));
				normal *= sign(p);
				float edge = saturate(1 - inset / edgeWidth);
				float bend = edge * edge;
				float2 offset = normal * refraction * bend;
				float2 uv = (input.position.xy - origin + offset) * inverseSize;
				float4 scene;
				[branch] if (blur > 0)
					scene = backdropFilter(uv, float2(0, inverseSize.y));
				else
					scene = backdropSample(uv);
				[branch] if (highlight == 0 && refraction == 0)
					return lerp(scene, float4(input.color.rgb, 1), opacity) * input.color.a;
				float contrast = dot(abs(scene.rgb - input.color.rgb), float3(0.213, 0.715, 0.072));
				float density = opacity + opacity * (1 - opacity) * contrast;
				float4 color = lerp(scene, float4(input.color.rgb, 1), density);
				float2 local = p / halfSize;
				float wash = saturate(0.5 - 0.45 * local.y + 0.15 * local.x * lightDirection.x);
				float rim = saturate(1 - abs(inset - 0.85));
				float shine = highlight * (0.17 * wash + rim * (0.16 + 0.52 * saturate(dot(normal, lightDirection))));
				color.rgb = lerp(color.rgb, color.aaa, shine);
				return color * input.color.a;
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

	bool D3D11Backend::createGlassPipeline()
	{
		if ((!effectConstants && !createEffectPipeline()) || (!blurKernel && !createBlurPipeline()))
			return false;
		Microsoft::WRL::ComPtr<ID3DBlob> horizontal;
		Microsoft::WRL::ComPtr<ID3DBlob> glass;
		if (!compileShader("psGlassHorizontal", "ps_5_0", horizontal.GetAddressOf()) ||
			!compileShader("psGlass", "ps_5_0", glass.GetAddressOf()))
			return false;
		D3D11_BUFFER_DESC desc{};
		desc.ByteWidth = sizeof(GlassConstants);
		desc.Usage = D3D11_USAGE_DYNAMIC;
		desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		return SUCCEEDED(device->CreatePixelShader(horizontal->GetBufferPointer(), horizontal->GetBufferSize(),
				nullptr, glassBlurShader.ReleaseAndGetAddressOf()))
			&& SUCCEEDED(device->CreatePixelShader(glass->GetBufferPointer(), glass->GetBufferSize(),
				nullptr, glassShader.ReleaseAndGetAddressOf()))
			&& SUCCEEDED(device->CreateBuffer(&desc, nullptr, glassConstants.GetAddressOf()));
	}

	bool D3D11Backend::createBlurPipeline()
	{
		Microsoft::WRL::ComPtr<ID3DBlob> shader;
		if (!compileShader("psBlur", "ps_5_0", shader.GetAddressOf()))
			return false;
		D3D11_BUFFER_DESC buffer{};
		buffer.ByteWidth = sizeof(BlurKernel);
		buffer.Usage = D3D11_USAGE_DYNAMIC;
		buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		buffer.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		return SUCCEEDED(device->CreatePixelShader(shader->GetBufferPointer(), shader->GetBufferSize(), nullptr,
				blurShader.ReleaseAndGetAddressOf()))
			&& SUCCEEDED(device->CreateBuffer(&buffer, nullptr, blurKernel.GetAddressOf()));
	}

	bool D3D11Backend::updateBlurKernel(float sigma)
	{
		if (!(sigma > 0 && sigma <= kMaxSigma))
			return false;
		if (sigma == previousSigma)
		{
			blurKernel.Swap(previousKernel);
			std::swap(kernelSigma, previousSigma);
			return true;
		}
		if (kernelSigma > 0 && !previousKernel)
		{
			D3D11_BUFFER_DESC desc{};
			blurKernel->GetDesc(&desc);
			if (FAILED(device->CreateBuffer(&desc, nullptr, previousKernel.GetAddressOf())))
				return false;
		}
		BlurKernel kernel{};
		const UINT radius = static_cast<UINT>(std::ceil(3.0f * sigma));
		const float factor = -0.5f / sigma / sigma;
		float sum = 1.0f;
		for (UINT i = 1; i <= radius; i += 2)
		{
			const float first = std::exp(factor * i * i);
			const float second = i < radius ? std::exp(factor * (i + 1) * (i + 1)) : 0.0f;
			const float weight = first + second;
			if (weight == 0)
				break;
			kernel.pairs[kernel.count++] = { i + second / weight, weight, first, second };
			sum += 2 * weight;
		}
		kernel.center = 1.0f / sum;
		for (UINT i = 0; i < kernel.count; ++i)
		{
			auto& pair = kernel.pairs[i];
			pair.weight *= kernel.center;
			pair.first *= kernel.center;
			pair.second *= kernel.center;
		}
		D3D11_MAPPED_SUBRESOURCE mapped{};
		auto* buffer = previousKernel ? previousKernel.Get() : blurKernel.Get();
		if (FAILED(deviceContext->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
			return false;
		std::memcpy(mapped.pData, &kernel, sizeof(kernel));
		deviceContext->Unmap(buffer, 0);
		if (previousKernel)
		{
			blurKernel.Swap(previousKernel);
			previousSigma = kernelSigma;
		}
		kernelSigma = sigma;
		return true;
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

		if (!createVertexBuffer(1024) || !createIndexBuffer(2048))
			return false;

		return true;
	}
}
