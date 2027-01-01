#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <Windows.h>
#include <d3d11_1.h>
#include <wrl/client.h>
#include "../orbis.h"

namespace orbis
{
	struct FrameStats
	{
		std::size_t vertices = 0;
		std::size_t indices = 0;
		std::size_t commands = 0;
		std::size_t drawCalls = 0;
		std::size_t backdropCopies = 0;
		std::uint64_t backdropPixels = 0;
		std::uint64_t uploadBytes = 0;
	};

	class D3D11Backend
	{
	public:
		D3D11Backend(ID3D11Device* device, ID3D11DeviceContext* deviceContext);
		~D3D11Backend();

		D3D11Backend(const D3D11Backend&) = delete;
		D3D11Backend& operator=(const D3D11Backend&) = delete;

		bool valid() const noexcept;
		void beginFrameStats() noexcept;
		FrameStats endFrameStats() noexcept;
		void draw(const DrawData& data);
		void drawFinalPass(const DrawData& data);
		Texture createTexture(const Image& image);
		Texture createRenderTarget(UINT width, UINT height);
		bool resizeRenderTarget(Texture& target, UINT width, UINT height);
		bool drawToTexture(Texture target, const DrawData& data, Color clear = { 0, 0, 0, 0 });
		bool gaussianBlur(Texture source, Texture scratch, Texture destination, float sigma = 2.0f);
		bool execute(std::span<const RenderCommand> commands);
		void destroyTexture(Texture texture);

	private:
		FrameStats stats;
		bool collectingStats = false;

		struct TextureSlot
		{
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
			Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
			UINT width = 0;
			UINT height = 0;
			std::uintptr_t id = 0;
			UINT nextFree = 0;
		};

		UINT freeTexture = 0;
		Texture storeTexture(TextureSlot slot);
		TextureSlot* findTexture(std::uintptr_t id) noexcept;
		TextureSlot* renderTarget(Texture texture) noexcept;
		bool allocateTarget(TextureSlot& slot, UINT width, UINT height);
		bool createTargetPipeline();
		bool createEffectPipeline();
		bool createBlurPipeline();
		bool updateBlurKernel(float sigma);
		struct BackdropSource;
		struct Capture
		{
			TextureSlot scratch;
			Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
			UINT width = 0;
			UINT height = 0;
		};
		bool createGlassPipeline();
		bool drawGlass(BackdropSource& source, const Backdrop& glass, const DrawCommand& command,
			const D3D11_VIEWPORT& viewport, const D3D11_RECT& scissor);
		bool runPasses(std::span<const RenderCommand> commands, ID3D11RenderTargetView* output);
		struct EffectState;
		bool submitEffect(const EffectCommand& effect, Vec2 size, EffectState& state);
		void bindTarget(ID3D11RenderTargetView* target);
		template<typename Submit>
		bool withState(bool targets, bool effects, bool blur, Submit&& render);
		bool prepare(const DrawData& data);
		void bindCommonState();
		void submit(const DrawData& data, bool reuseGeometry = false);
		bool createDeviceObjects();
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> createTextureView(
			const std::uint8_t* pixels, UINT width, UINT height);
		bool createDynamicBuffer(Microsoft::WRL::ComPtr<ID3D11Buffer>& buffer, UINT bytes, D3D11_BIND_FLAG bind);
		bool growBuffer(Microsoft::WRL::ComPtr<ID3D11Buffer>& buffer, UINT& capacity, std::size_t bytes, D3D11_BIND_FLAG bind);
		bool uploadBuffer(ID3D11Buffer* buffer, const void* data, std::size_t bytes);
		bool updateVertexBuffer(const std::vector<Vertex>& vertices);
		bool updateIndexBuffer(const DrawData& data);
		bool updateProjection(Vec2 displaySize);

		Microsoft::WRL::ComPtr<ID3D11Device> device;
		Microsoft::WRL::ComPtr<ID3D11DeviceContext> deviceContext;
		Microsoft::WRL::ComPtr<ID3D11DeviceContext1> context1;
		Microsoft::WRL::ComPtr<ID3D11VertexShader> vertexShader;
		Microsoft::WRL::ComPtr<ID3D11PixelShader> pixelShader;
		Microsoft::WRL::ComPtr<ID3D11PixelShader> targetShader;
		Microsoft::WRL::ComPtr<ID3D11VertexShader> effectVertexShader;
		Microsoft::WRL::ComPtr<ID3D11PixelShader> effectPixelShader;
		Microsoft::WRL::ComPtr<ID3D11Buffer> effectConstants;
		Microsoft::WRL::ComPtr<ID3D11PixelShader> blurShader;
		Microsoft::WRL::ComPtr<ID3D11Buffer> blurKernel;
		float kernelSigma = -1.0f;
		Microsoft::WRL::ComPtr<ID3D11Buffer> previousKernel;
		float previousSigma = -1.0f;
		Capture captures[2];
		Microsoft::WRL::ComPtr<ID3D11Buffer> glassConstants;
		Microsoft::WRL::ComPtr<ID3D11PixelShader> glassShader;
		Microsoft::WRL::ComPtr<ID3D11PixelShader> glassBlurShader;
		Microsoft::WRL::ComPtr<ID3D11BlendState> additiveBlendState;
		Microsoft::WRL::ComPtr<ID3D11InputLayout> inputLayout;
		Microsoft::WRL::ComPtr<ID3D11RasterizerState> rasterizerState;
		Microsoft::WRL::ComPtr<ID3D11BlendState> blendState;
		Microsoft::WRL::ComPtr<ID3D11BlendState> targetBlendState;
		Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depthStencilState;
		Microsoft::WRL::ComPtr<ID3D11Buffer> constantBuffer;
		Microsoft::WRL::ComPtr<ID3D11Buffer> vertexBuffer;
		Microsoft::WRL::ComPtr<ID3D11Buffer> indexBuffer;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> whiteTexture;
		Microsoft::WRL::ComPtr<ID3D11SamplerState> samplerState;
		std::vector<TextureSlot> textures;
		std::vector<DrawCommand> batches;
		Vec2 projectionSize{};
		UINT vertexCapacityBytes = 0;
		UINT indexCapacityBytes = 0;
	};
}
