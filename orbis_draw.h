#pragma once

#include "orbis.h"

namespace orbis::detail
{
	void addQuad(DrawData& data, Rect rect, std::uint32_t color);
	void addQuad(DrawData& data, Rect rect, const Gradient& gradient);
	void addGradientQuad(DrawData& data, Rect bounds, const Gradient& gradient, Rect quad);
	void addTexturedQuad(DrawData& data, Rect rect, Rect uv, std::uint32_t color);
	void addImage(DrawData& data, Rect rect, std::uint32_t color);
	void addSegment(DrawData& data, Vec2 from, Vec2 to, std::uint32_t fromColor, std::uint32_t toColor, float halfThickness);
	void addRoundedRectFill(DrawData& data, Rect rect, float rounding, std::uint32_t color);
	void addRoundedRectFill(DrawData& data, Rect rect, float rounding, const Gradient& gradient);
	void addRoundedRectStroke(DrawData& data, Rect rect, float rounding, float thickness, std::uint32_t color);
	void addRoundedRectStroke(DrawData& data, Rect rect, float rounding, float thickness, const Gradient& gradient);
	void addFillCircle(DrawData& data, Vec2 center, float radius, std::uint32_t innerColor, std::uint32_t outerColor);
	void addStrokeCircle(DrawData& data, Vec2 center, float radius, float thickness, std::uint32_t innerColor, std::uint32_t outerColor);
	void addCommand(DrawData& data, Rect clip, std::uint32_t indexCount, std::uintptr_t textureId);
}
