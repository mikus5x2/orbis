#pragma once

#include "orbis.h"

namespace orbis::detail
{
	void addShadow(DrawData& data, Rect rect, Rect uv, std::uint32_t color, float radius, Vec2 offset);
	void addGlow(DrawData& data, Rect rect, Rect uv, std::uint32_t color, float radius);
	void addQuad(DrawData& data, Rect rect, std::uint32_t color, Vec2 whiteUv);
	void addQuad(DrawData& data, Rect rect, const Gradient& gradient, Vec2 whiteUv);
	void addGradientQuad(DrawData& data, Rect bounds, const Gradient& gradient, Rect quad, Vec2 whiteUv);
	void addTexturedQuad(DrawData& data, Rect rect, Rect uv, std::uint32_t color);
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
	void addCommand(std::vector<DrawCommand>& commands, std::uint32_t offset, Rect clip,
		std::uint32_t indexCount, std::uintptr_t textureId, int z);
}
