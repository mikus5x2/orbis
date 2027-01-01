#pragma once

#include "orbis.h"

namespace orbis::detail
{
	inline constexpr int maxBakedRadius = 10;

	constexpr int cornerColumn(int radius)
	{
		return (radius - 1) * (radius + 2) / 2;
	}

	void addCornerGrid(DrawData& data, Rect rect, Rect atlas, std::uint32_t color, int radius);
	void addShadow(DrawData& data, Rect rect, Rect uv, std::uint32_t color, float radius, Vec2 offset);
	void addGlow(DrawData& data, Rect rect, Rect uv, std::uint32_t color, float radius);

	inline void writeQuadIndices(Index* out, Index base)
	{
		out[0] = base;
		out[1] = base + 1;
		out[2] = base + 2;
		out[3] = base;
		out[4] = base + 2;
		out[5] = base + 3;
	}

	inline void addQuad(DrawData& data, Rect rect, std::uint32_t color, Vec2 uv)
	{
		const auto base = static_cast<Index>(data.vertices.size());
		data.vertices.resize(data.vertices.size() + 4);
		auto* vertices = data.vertices.data() + base;
		vertices[0] = { { rect.x, rect.y }, uv, color };
		vertices[1] = { { rect.right(), rect.y }, uv, color };
		vertices[2] = { { rect.right(), rect.bottom() }, uv, color };
		vertices[3] = { { rect.x, rect.bottom() }, uv, color };
		const auto start = data.indices.size();
		data.indices.resize(start + 6);
		writeQuadIndices(data.indices.data() + start, base);
	}

	void addQuad(DrawData& data, Rect rect, const Gradient& gradient, Vec2 whiteUv);
	void addGradientQuad(DrawData& data, Rect bounds, const Gradient& gradient, Rect quad, Vec2 whiteUv);
	inline void addTexturedQuad(DrawData& data, Rect rect, Rect uv, std::uint32_t color)
	{
		const auto base = static_cast<Index>(data.vertices.size());
		data.vertices.insert(data.vertices.end(), {
			{ { rect.x, rect.y }, { uv.x, uv.y }, color },
			{ { rect.right(), rect.y }, { uv.right(), uv.y }, color },
			{ { rect.right(), rect.bottom() }, { uv.right(), uv.bottom() }, color },
			{ { rect.x, rect.bottom() }, { uv.x, uv.bottom() }, color }
		});
		data.indices.insert(data.indices.end(), { base, base + 1, base + 2, base, base + 2, base + 3 });
	}
	void addImage(DrawData& data, Rect rect, std::uint32_t color);
	void addSegment(DrawData& data, Vec2 from, Vec2 to, std::uint32_t fromColor, std::uint32_t toColor,
		float halfThickness, Vec2 whiteUv);
	void addRoundedRectFill(DrawData& data, Rect rect, float rounding, std::uint32_t color, Vec2 whiteUv);
	void addRoundedRectFill(DrawData& data, Rect rect, float rounding, const Gradient& gradient, Vec2 whiteUv);
	void addRoundedRectStroke(DrawData& data, Rect rect, float rounding, float thickness,
		std::uint32_t color, Vec2 whiteUv);
	void addRoundedRectStroke(DrawData& data, Rect rect, float rounding, float thickness,
		const Gradient& gradient, Vec2 whiteUv);
	void addFillCircle(DrawData& data, Vec2 center, float radius, std::uint32_t innerColor,
		std::uint32_t outerColor, Vec2 whiteUv);
	void addStrokeCircle(DrawData& data, Vec2 center, float radius, float thickness, std::uint32_t innerColor,
		std::uint32_t outerColor, Vec2 whiteUv);
	inline void addCommand(std::vector<DrawCommand>& commands, std::uint32_t offset, Rect clip,
		std::uint32_t indexCount, std::uintptr_t textureId, int z)
	{
		if (indexCount == 0)
			return;

		if (!commands.empty())
		{
			auto& last = commands.back();
			if (!last.backdrop && last.z == z &&
				last.textureId == textureId &&
				last.clipRect.x == clip.x && last.clipRect.y == clip.y &&
				last.clipRect.width == clip.width && last.clipRect.height == clip.height &&
				last.indexOffset + last.indexCount == offset)
			{
				last.indexCount += indexCount;
				return;
			}
		}

		commands.push_back({ offset, indexCount, clip, textureId, z });
	}
}
