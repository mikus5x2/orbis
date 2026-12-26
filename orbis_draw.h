#pragma once

#include "orbis.h"

namespace orbis::detail
{
	void addQuad(DrawData& data, Rect rect, std::uint32_t color);
	void addSegment(DrawData& data, Vec2 from, Vec2 to, std::uint32_t color, float halfThickness);
	void addRoundedRectFill(DrawData& data, Rect rect, float rounding, std::uint32_t color);
	void addRoundedRectStroke(DrawData& data, Rect rect, float rounding, float thickness, std::uint32_t color);
	void addFillCircle(DrawData& data, Vec2 center, float radius, std::uint32_t color);
	void addStrokeCircle(DrawData& data, Vec2 center, float radius, float thickness, std::uint32_t color);
	void addCommand(DrawData& data, Vec2 displaySize, std::uint32_t indexCount);
}
