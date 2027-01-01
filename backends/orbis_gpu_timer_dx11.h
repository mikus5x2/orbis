#pragma once

#include <d3d11.h>
#include <wrl/client.h>
#include <array>

namespace orbis
{
	class D3D11GpuTimer
	{
		using Query = Microsoft::WRL::ComPtr<ID3D11Query>;
		struct Sample
		{
			Query interval, start, stop;
		};

		std::array<Sample, 8> samples;
		std::size_t head = 0;
		std::size_t pending = 0;
		bool active = false;
		bool failed = false;

		bool initialize(ID3D11DeviceContext* context)
		{
			Microsoft::WRL::ComPtr<ID3D11Device> device;
			context->GetDevice(&device);
			for (auto& sample : samples)
			{
				const D3D11_QUERY_DESC interval{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
				const D3D11_QUERY_DESC timestamp{ D3D11_QUERY_TIMESTAMP, 0 };
				if (FAILED(device->CreateQuery(&interval, &sample.interval)) ||
					FAILED(device->CreateQuery(&timestamp, &sample.start)) ||
					FAILED(device->CreateQuery(&timestamp, &sample.stop)))
					return false;
			}
			return true;
		}

	public:
		bool begin(ID3D11DeviceContext* context)
		{
			if (active || failed || pending == samples.size())
				return false;
			if (!samples[0].interval && !initialize(context))
			{
				failed = true;
				return false;
			}
			auto& sample = samples[(head + pending) % samples.size()];
			context->Begin(sample.interval.Get());
			context->End(sample.start.Get());
			active = true;
			return true;
		}

		void end(ID3D11DeviceContext* context)
		{
			if (!active)
				return;
			auto& sample = samples[(head + pending) % samples.size()];
			context->End(sample.stop.Get());
			context->End(sample.interval.Get());
			++pending;
			active = false;
		}

		bool hasPending() const noexcept { return pending != 0; }

		bool poll(ID3D11DeviceContext* context, double& microseconds)
		{
			if (!pending)
				return false;
			auto& sample = samples[head];
			D3D11_QUERY_DATA_TIMESTAMP_DISJOINT timing{};
			UINT64 start = 0, stop = 0;
			constexpr UINT flags = D3D11_ASYNC_GETDATA_DONOTFLUSH;
			HRESULT hr = context->GetData(sample.interval.Get(), &timing, sizeof(timing), flags);
			if (hr == S_OK && !timing.Disjoint && timing.Frequency)
			{
				hr = context->GetData(sample.stop.Get(), &stop, sizeof(stop), flags);
				if (hr == S_OK)
					hr = context->GetData(sample.start.Get(), &start, sizeof(start), flags);
			}
			if (hr == S_FALSE)
				return false;
			head = (head + 1) % samples.size();
			--pending;
			if (FAILED(hr) || timing.Disjoint || !timing.Frequency || stop < start)
				return false;
			microseconds = double(stop - start) * 1e6 / double(timing.Frequency);
			return true;
		}
	};
}
