#include "orbis_draw.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace orbis::detail
{
	namespace
	{
		constexpr float kPi = std::numbers::pi_v<float>;
		constexpr float kAaSize = 1.0f;
		constexpr float kArcTolerance = 0.1f;
		constexpr int kMinArcSegments = 16;
		constexpr int kMaxArcSegments = 256;
		constexpr int kMaxCornerSegments = 32;
		constexpr int kMaxPathPoints = 4 * (kMaxCornerSegments + 1);

		using PathBuffer = std::array<Vec2, kMaxPathPoints>;
		using CornerTable = std::array<Vec2, kMaxCornerSegments + 1>;

		struct PackedGradient
		{
			std::uint32_t topLeft;
			std::uint32_t topRight;
			std::uint32_t bottomRight;
			std::uint32_t bottomLeft;
		};

		void addVertex(DrawData& data, Vec2 position, Vec2 uv, std::uint32_t color)
		{
			data.vertices.push_back({ position, uv, color });
		}

		void addQuadIndices(DrawData& data, Index base)
		{
			data.indices.insert(data.indices.end(), { base, base + 1, base + 2, base, base + 2, base + 3 });
		}

		void addQuad(DrawData& data, Rect rect, std::uint32_t topLeft, std::uint32_t topRight,
			std::uint32_t bottomRight, std::uint32_t bottomLeft, Vec2 whiteUv)
		{
			const auto baseVertex = static_cast<std::uint32_t>(data.vertices.size());
			const float left = rect.x;
			const float top = rect.y;
			const float right = rect.right();
			const float bottom = rect.bottom();

			addVertex(data, { left, top }, whiteUv, topLeft);
			addVertex(data, { right, top }, whiteUv, topRight);
			addVertex(data, { right, bottom }, whiteUv, bottomRight);
			addVertex(data, { left, bottom }, whiteUv, bottomLeft);

			addQuadIndices(data, baseVertex);
		}

		std::uint32_t lerpColor(std::uint32_t a, std::uint32_t b, float t)
		{
			const auto channel = [t](std::uint32_t from, std::uint32_t to)
			{
				return static_cast<std::uint32_t>(
					static_cast<float>(from) + (static_cast<float>(to) - static_cast<float>(from)) * t + 0.5f);
			};

			return channel(a & 0xFFu, b & 0xFFu)
				| (channel((a >> 8) & 0xFFu, (b >> 8) & 0xFFu) << 8)
				| (channel((a >> 16) & 0xFFu, (b >> 16) & 0xFFu) << 16)
				| (channel((a >> 24) & 0xFFu, (b >> 24) & 0xFFu) << 24);
		}

		PackedGradient packGradient(const Gradient& gradient)
		{
			return {
				gradient.topLeft.packed(),
				gradient.topRight.packed(),
				gradient.bottomRight.packed(),
				gradient.bottomLeft.packed()
			};
		}

		std::uint32_t sampleGradient(const PackedGradient& gradient, float u, float v)
		{
			const std::uint32_t top = lerpColor(gradient.topLeft, gradient.topRight, u);
			const std::uint32_t bottom = lerpColor(gradient.bottomLeft, gradient.bottomRight, u);
			return lerpColor(top, bottom, v);
		}

		std::uint32_t sampleGradient(const PackedGradient& gradient, Rect rect, Vec2 point)
		{
			const float u = std::clamp((point.x - rect.x) / rect.width, 0.0f, 1.0f);
			const float v = std::clamp((point.y - rect.y) / rect.height, 0.0f, 1.0f);
			return sampleGradient(gradient, u, v);
		}

		int roundedRectSegments(float radius)
		{
			const float scaled = std::ceil(radius * 0.5f);
			return static_cast<int>(std::clamp(scaled, 3.0f, static_cast<float>(kMaxCornerSegments)));
		}

		const CornerTable& cornerTable(int segments)
		{
			static const std::array<CornerTable, kMaxCornerSegments + 1> tables = []()
			{
				std::array<CornerTable, kMaxCornerSegments + 1> result{};
				for (int count = 1; count <= kMaxCornerSegments; ++count)
				{
					for (int i = 0; i <= count; ++i)
					{
						const float angle = kPi * 0.5f * static_cast<float>(i) / static_cast<float>(count);
						result[static_cast<std::size_t>(count)][static_cast<std::size_t>(i)] = {
							std::cos(angle), std::sin(angle)
						};
					}
				}
				return result;
			}();
			return tables[static_cast<std::size_t>(std::clamp(segments, 1, kMaxCornerSegments))];
		}

		const std::vector<Vec2>& arcTable(int segments)
		{
			thread_local std::array<std::vector<Vec2>, kMaxArcSegments + 1> tables;
			const int count = std::clamp(segments, 1, kMaxArcSegments);
			std::vector<Vec2>& table = tables[static_cast<std::size_t>(count)];
			if (table.empty())
			{
				table.resize(static_cast<std::size_t>(count));
				for (int i = 0; i < count; ++i)
				{
					const float angle = kPi * 2.0f * static_cast<float>(i) / static_cast<float>(count);
					table[static_cast<std::size_t>(i)] = { std::cos(angle), std::sin(angle) };
				}
			}
			return table;
		}

		int buildRoundedRectPath(Rect rect, float radius, const CornerTable& table, int cornerSegments, PathBuffer& out)
		{
			const float maxRadius = std::min(rect.width, rect.height) * 0.5f;
			const float r = std::clamp(radius, 0.0f, maxRadius);
			const Vec2 centers[4] = {
				{ rect.x + r, rect.y + r },
				{ rect.right() - r, rect.y + r },
				{ rect.right() - r, rect.bottom() - r },
				{ rect.x + r, rect.bottom() - r }
			};

			const int stride = cornerSegments + 1;
			for (int i = 0; i < stride; ++i)
			{
				const Vec2 d = table[i] * r;
				out[i] = centers[0] - d;
				out[stride + i] = centers[1] + Vec2{ d.y, -d.x };
				out[2 * stride + i] = centers[2] + d;
				out[3 * stride + i] = centers[3] + Vec2{ -d.y, d.x };
			}
			return 4 * stride;
		}

		std::uint32_t scaleThicknessAlpha(std::uint32_t color, float thickness)
		{
			if (thickness >= 1.0f)
				return color;

			const float clamped = std::clamp(thickness, 0.0f, 1.0f);
			const auto alpha = static_cast<std::uint32_t>(static_cast<float>(color >> 24) * clamped + 0.5f);
			return (color & 0x00FFFFFFu) | (alpha << 24);
		}

		int arcSegments(float radius)
		{
			const float step = 2.0f * std::acos(std::clamp(1.0f - kArcTolerance / radius, -1.0f, 1.0f));
			const float count = std::ceil(kPi * 2.0f / step);
			return static_cast<int>(std::clamp(count, static_cast<float>(kMinArcSegments), static_cast<float>(kMaxArcSegments)));
		}

		template <typename ColorAt>
		void addRoundedRectFillImpl(DrawData& data, Rect rect, float rounding, Vec2 whiteUv, ColorAt colorAt)
		{
			const float smallest = std::min(rect.width, rect.height);
			const float half = std::min(smallest, kAaSize) * 0.5f;
			const int cornerSegments = roundedRectSegments(rounding + half);
			const CornerTable& table = cornerTable(cornerSegments);

			PathBuffer contour;
			PathBuffer fringe;
			const int count = buildRoundedRectPath(
				{ rect.x + half, rect.y + half, rect.width - half * 2.0f, rect.height - half * 2.0f },
				rounding - half,
				table,
				cornerSegments,
				contour);
			buildRoundedRectPath(
				{ rect.x - half, rect.y - half, rect.width + half * 2.0f, rect.height + half * 2.0f },
				rounding + half,
				table,
				cornerSegments,
				fringe);

			const Vec2 center{ rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f };
			const auto base = static_cast<std::uint32_t>(data.vertices.size());
			addVertex(data, center, whiteUv, colorAt(center));

			for (int i = 0; i < count; ++i)
			{
				const auto color = colorAt(contour[i]);
				addVertex(data, contour[i], whiteUv, color);
				addVertex(data, fringe[i], whiteUv, color & 0x00FFFFFFu);
			}

			for (int i = 0; i < count; ++i)
			{
				const auto a = base + 1 + static_cast<std::uint32_t>(i) * 2;
				const auto b = i + 1 == count ? base + 1 : a + 2;
				data.indices.insert(data.indices.end(), { base, a, b, a, a + 1, b, b, a + 1, b + 1 });
			}
		}

		template <typename ColorAt>
		void addRoundedRectStrokeImpl(DrawData& data, Rect rect, float rounding, float thickness,
			Vec2 whiteUv, ColorAt colorAt)
		{
			const float smallest = std::min(rect.width, rect.height);
			const float half = std::min(smallest, kAaSize) * 0.5f;
			const int cornerSegments = roundedRectSegments(rounding + half);
			const float maxInset = smallest * 0.5f;
			const float width = std::max(thickness, kAaSize);
			const float innerOpaqueInset = std::clamp(width - half, 0.0f, maxInset);
			const float innerFeatherInset = std::clamp(width + half, 0.0f, maxInset);
			const CornerTable& table = cornerTable(cornerSegments);

			PathBuffer outerFringe;
			PathBuffer outer;
			PathBuffer inner;
			PathBuffer innerFringe;

			const int count = buildRoundedRectPath(
				{ rect.x - half, rect.y - half, rect.width + half * 2.0f, rect.height + half * 2.0f },
				rounding + half,
				table,
				cornerSegments,
				outerFringe);
			buildRoundedRectPath(
				{ rect.x + half, rect.y + half, rect.width - half * 2.0f, rect.height - half * 2.0f },
				std::max(rounding - half, 0.0f),
				table,
				cornerSegments,
				outer);
			buildRoundedRectPath(
				{
					rect.x + innerOpaqueInset,
					rect.y + innerOpaqueInset,
					rect.width - innerOpaqueInset * 2.0f,
					rect.height - innerOpaqueInset * 2.0f
				},
				std::max(rounding - innerOpaqueInset, 0.0f),
				table,
				cornerSegments,
				inner);
			buildRoundedRectPath(
				{
					rect.x + innerFeatherInset,
					rect.y + innerFeatherInset,
					rect.width - innerFeatherInset * 2.0f,
					rect.height - innerFeatherInset * 2.0f
				},
				std::max(rounding - innerFeatherInset, 0.0f),
				table,
				cornerSegments,
				innerFringe);

			const auto base = static_cast<Index>(data.vertices.size());
			for (int i = 0; i < count; ++i)
			{
				const auto outerColor = colorAt(outer[i]);
				const auto innerColor = colorAt(inner[i]);
				addVertex(data, outerFringe[i], whiteUv, outerColor & 0x00FFFFFFu);
				addVertex(data, outer[i], whiteUv, outerColor);
				addVertex(data, inner[i], whiteUv, innerColor);
				addVertex(data, innerFringe[i], whiteUv, innerColor & 0x00FFFFFFu);
			}

			for (Index lane = 0; lane < 3; ++lane)
			{
				for (int i = 0; i < count; ++i)
				{
					const Index a = base + lane + i * 4;
					const Index b = i + 1 == count ? base + lane : a + 4;
					data.indices.insert(data.indices.end(), { a, a + 1, b, b, a + 1, b + 1 });
				}
			}
		}
	}

	void addQuad(DrawData& data, Rect rect, std::uint32_t color, Vec2 whiteUv)
	{
		addQuad(data, rect, color, color, color, color, whiteUv);
	}

	void addQuad(DrawData& data, Rect rect, const Gradient& gradient, Vec2 whiteUv)
	{
		const PackedGradient packed = packGradient(gradient);
		addQuad(data, rect, packed.topLeft, packed.topRight, packed.bottomRight, packed.bottomLeft, whiteUv);
	}

	void addGradientQuad(DrawData& data, Rect bounds, const Gradient& gradient, Rect quad, Vec2 whiteUv)
	{
		const PackedGradient packed = packGradient(gradient);
		const std::uint32_t topLeft = sampleGradient(packed, bounds, { quad.x, quad.y });
		const std::uint32_t topRight = sampleGradient(packed, bounds, { quad.right(), quad.y });
		const std::uint32_t bottomRight = sampleGradient(packed, bounds, { quad.right(), quad.bottom() });
		const std::uint32_t bottomLeft = sampleGradient(packed, bounds, { quad.x, quad.bottom() });
		addQuad(data, quad, topLeft, topRight, bottomRight, bottomLeft, whiteUv);
	}

	void addShadow(DrawData& data, Rect rect, Rect uv, std::uint32_t color, float radius, Vec2 offset)
	{
		const float left = rect.x + offset.x;
		const float top = rect.y + offset.y;
		const float right = left + rect.width;
		const float bottom = top + rect.height;
		const float insetX = std::min(radius, rect.width * 0.5f);
		const float insetY = std::min(radius, rect.height * 0.5f);
		const float x[]{ left - radius, left + insetX, right - insetX, right + radius };
		const float y[]{ top - radius, top + insetY, bottom - insetY, bottom + radius };
		const float u[]{ uv.x, uv.right(), uv.right(), uv.x };
		const float v[]{ uv.y, uv.bottom(), uv.bottom(), uv.y };
		const Index base = static_cast<Index>(data.vertices.size());
		for (int row = 0; row < 4; ++row)
			for (int col = 0; col < 4; ++col)
				addVertex(data, { x[col], y[row] }, { u[col], v[row] }, color);

		constexpr Index grid[]{
			0, 1, 5, 0, 5, 4, 1, 2, 6, 1, 6, 5, 2, 3, 7, 2, 7, 6,
			4, 5, 9, 4, 9, 8, 6, 7, 11, 6, 11, 10,
			8, 9, 13, 8, 13, 12, 9, 10, 14, 9, 14, 13, 10, 11, 15, 10, 15, 14,
			5, 6, 10, 5, 10, 9
		};
		const bool exposed = std::abs(offset.x) > insetX || std::abs(offset.y) > insetY;
		const std::size_t count = exposed ? 54 : 48;
		const auto start = data.indices.size();
		data.indices.resize(start + count);
		for (std::size_t i = 0; i < count; ++i)
			data.indices[start + i] = base + grid[i];
	}

	void addGlow(DrawData& data, Rect rect, Rect uv, std::uint32_t color, float radius)
	{
		const Rect outer{ rect.x - radius, rect.y - radius, rect.width + 2 * radius, rect.height + 2 * radius };
		if (rect.width == rect.height)
		{
			addTexturedQuad(data, outer, uv, color);
			return;
		}

		const bool vertical = rect.height > rect.width;
		const float start = vertical ? outer.y : outer.x;
		const float end = vertical ? outer.bottom() : outer.right();
		const float cap = std::min(outer.width, outer.height) * 0.5f;
		const float axis[]{ start, start + cap, end - cap, end };
		const float mid = uv.x + uv.width * 0.5f;
		const float u[]{ uv.x, mid, mid, uv.right() };
		const Index base = static_cast<Index>(data.vertices.size());
		for (int i = 0; i < 4; ++i)
		{
			const Vec2 a = vertical ? Vec2{ outer.right(), axis[i] } : Vec2{ axis[i], outer.y };
			const Vec2 b = vertical ? Vec2{ outer.x, axis[i] } : Vec2{ axis[i], outer.bottom() };
			addVertex(data, a, { u[i], uv.y }, color);
			addVertex(data, b, { u[i], uv.bottom() }, color);
		}
		data.indices.insert(data.indices.end(), {
			base, base + 2, base + 3, base, base + 3, base + 1,
			base + 2, base + 4, base + 5, base + 2, base + 5, base + 3,
			base + 4, base + 6, base + 7, base + 4, base + 7, base + 5 });
	}

	void addTexturedQuad(DrawData& data, Rect rect, Rect uv, std::uint32_t color)
	{
		const auto baseVertex = static_cast<std::uint32_t>(data.vertices.size());
		const float left = rect.x;
		const float top = rect.y;
		const float right = rect.right();
		const float bottom = rect.bottom();
		const float u0 = uv.x;
		const float v0 = uv.y;
		const float u1 = uv.right();
		const float v1 = uv.bottom();

		addVertex(data, { left, top }, { u0, v0 }, color);
		addVertex(data, { right, top }, { u1, v0 }, color);
		addVertex(data, { right, bottom }, { u1, v1 }, color);
		addVertex(data, { left, bottom }, { u0, v1 }, color);

		addQuadIndices(data, baseVertex);
	}

	void addImage(DrawData& data, Rect rect, std::uint32_t color)
	{
		addTexturedQuad(data, rect, { 0.0f, 0.0f, 1.0f, 1.0f }, color);
	}

	void addSegment(DrawData& data, Vec2 from, Vec2 to, std::uint32_t fromColor, std::uint32_t toColor,
		float halfThickness, Vec2 whiteUv)
	{
		const float dx = to.x - from.x;
		const float dy = to.y - from.y;
		const float lengthSq = dx * dx + dy * dy;
		if (halfThickness <= 0.0f || lengthSq <= 1e-12f)
			return;

		const float thickness = halfThickness * 2.0f;
		fromColor = scaleThicknessAlpha(fromColor, thickness);
		toColor = scaleThicknessAlpha(toColor, thickness);
		const float scale = 1.0f / std::sqrt(lengthSq);
		const float nx = -dy * scale;
		const float ny = dx * scale;
		const float coreOffset = std::max(halfThickness - kAaSize * 0.5f, 0.0f);
		const float outerOffset = halfThickness + kAaSize * 0.5f;
		const float offsets[4] = { outerOffset, coreOffset, -coreOffset, -outerOffset };
		const std::uint32_t fromColors[4] = {
			fromColor & 0x00FFFFFFu, fromColor, fromColor, fromColor & 0x00FFFFFFu
		};
		const std::uint32_t toColors[4] = {
			toColor & 0x00FFFFFFu, toColor, toColor, toColor & 0x00FFFFFFu
		};
		const auto baseVertex = static_cast<std::uint32_t>(data.vertices.size());

		for (int lane = 0; lane < 4; ++lane)
		{
			const float offset = offsets[lane];
			addVertex(data, { from.x + nx * offset, from.y + ny * offset }, whiteUv, fromColors[lane]);
			addVertex(data, { to.x + nx * offset, to.y + ny * offset }, whiteUv, toColors[lane]);
		}

		for (int lane = 0; lane < 3; ++lane)
		{
			const std::uint32_t from0 = baseVertex + static_cast<std::uint32_t>(lane) * 2;
			const std::uint32_t to0 = from0 + 1;
			const std::uint32_t from1 = from0 + 2;
			const std::uint32_t to1 = from0 + 3;
			data.indices.insert(data.indices.end(), { from0, to0, to1, from0, to1, from1 });
		}
	}

	void addRoundedRectFill(DrawData& data, Rect rect, float rounding, std::uint32_t color, Vec2 whiteUv)
	{
		addRoundedRectFillImpl(data, rect, rounding, whiteUv, [color](Vec2)
		{
			return color;
		});
	}

	void addRoundedRectFill(DrawData& data, Rect rect, float rounding, const Gradient& gradient, Vec2 whiteUv)
	{
		const PackedGradient packed = packGradient(gradient);
		addRoundedRectFillImpl(data, rect, rounding, whiteUv, [&](Vec2 point)
		{
			return sampleGradient(packed, rect, point);
		});
	}

	void addRoundedRectStroke(DrawData& data, Rect rect, float rounding, float thickness,
		std::uint32_t color, Vec2 whiteUv)
	{
		const std::uint32_t effectiveColor = scaleThicknessAlpha(color, thickness);
		addRoundedRectStrokeImpl(data, rect, rounding, thickness, whiteUv, [effectiveColor](Vec2)
		{
			return effectiveColor;
		});
	}

	void addRoundedRectStroke(DrawData& data, Rect rect, float rounding, float thickness,
		const Gradient& gradient, Vec2 whiteUv)
	{
		const PackedGradient packed = packGradient(gradient);
		addRoundedRectStrokeImpl(data, rect, rounding, thickness, whiteUv, [&](Vec2 point)
		{
			return scaleThicknessAlpha(sampleGradient(packed, rect, point), thickness);
		});
	}

	void addFillCircle(DrawData& data, Vec2 center, float radius, std::uint32_t innerColor,
		std::uint32_t outerColor, Vec2 whiteUv)
	{
		const int segments = arcSegments(radius);
		const float solidRadius = std::max(radius - kAaSize * 0.5f, 0.0f);
		const float outerRadius = radius + kAaSize * 0.5f;
		const std::uint32_t transparent = outerColor & 0x00FFFFFFu;
		const std::vector<Vec2>& circle = arcTable(segments);
		const auto baseVertex = static_cast<std::uint32_t>(data.vertices.size());
		addVertex(data, center, whiteUv, innerColor);

		for (int i = 0; i < segments; ++i)
		{
			const Vec2 direction = circle[static_cast<std::size_t>(i)];
			addVertex(data, { center.x + direction.x * solidRadius, center.y + direction.y * solidRadius }, whiteUv, outerColor);
		}

		for (int i = 0; i < segments; ++i)
		{
			const Vec2 direction = circle[static_cast<std::size_t>(i)];
			addVertex(data, { center.x + direction.x * outerRadius, center.y + direction.y * outerRadius }, whiteUv, transparent);
		}

		const auto contourBase = baseVertex + 1;
		const auto outerBase = contourBase + static_cast<std::uint32_t>(segments);
		for (int i = 0; i < segments; ++i)
		{
			const std::uint32_t next = static_cast<Index>(i + 1 == segments ? 0 : i + 1);
			const std::uint32_t c0 = contourBase + static_cast<std::uint32_t>(i);
			const std::uint32_t c1 = contourBase + next;
			const std::uint32_t o0 = outerBase + static_cast<std::uint32_t>(i);
			const std::uint32_t o1 = outerBase + next;
			data.indices.insert(data.indices.end(), { baseVertex, c0, c1, c0, c1, o1, c0, o1, o0 });
		}
	}

	void addStrokeCircle(DrawData& data, Vec2 center, float radius, float thickness,
		std::uint32_t innerColor, std::uint32_t outerColor, Vec2 whiteUv)
	{
		const int segments = arcSegments(radius);
		const std::uint32_t inner = scaleThicknessAlpha(innerColor, thickness);
		const std::uint32_t outer = scaleThicknessAlpha(outerColor, thickness);
		const float halfThickness = thickness * 0.5f;
		const float coreHalf = std::max(halfThickness - kAaSize * 0.5f, 0.0f);
		const float outerRadius = radius + coreHalf;
		const float innerRadius = std::max(radius - coreHalf, 0.0f);
		const float outerFeather = radius + halfThickness + kAaSize * 0.5f;
		const float innerFeather = std::max(radius - halfThickness - kAaSize * 0.5f, 0.0f);
		const std::uint32_t outerTransparent = outer & 0x00FFFFFFu;
		const std::uint32_t innerTransparent = inner & 0x00FFFFFFu;
		const std::vector<Vec2>& circle = arcTable(segments);
		const auto baseVertex = static_cast<std::uint32_t>(data.vertices.size());

		for (int i = 0; i < segments; ++i)
		{
			const Vec2 direction = circle[static_cast<std::size_t>(i)];
			addVertex(data, { center.x + direction.x * outerFeather, center.y + direction.y * outerFeather }, whiteUv, outerTransparent);
			addVertex(data, { center.x + direction.x * outerRadius, center.y + direction.y * outerRadius }, whiteUv, outer);
			addVertex(data, { center.x + direction.x * innerRadius, center.y + direction.y * innerRadius }, whiteUv, inner);
			addVertex(data, { center.x + direction.x * innerFeather, center.y + direction.y * innerFeather }, whiteUv, innerTransparent);
		}

		for (int i = 0; i < segments; ++i)
		{
			const std::uint32_t current = baseVertex + static_cast<std::uint32_t>(i) * 4;
			const std::uint32_t next = baseVertex + static_cast<Index>(i + 1 == segments ? 0 : i + 1) * 4;

			data.indices.insert(data.indices.end(), {
				current, next, next + 1, current, next + 1, current + 1,
				current + 1, next + 1, next + 2, current + 1, next + 2, current + 2,
				current + 2, next + 2, next + 3, current + 2, next + 3, current + 3
			});
		}
	}

	void addCommand(std::vector<DrawCommand>& commands, std::uint32_t offset, Rect clip,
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

		commands.push_back({ .indexOffset = offset, .indexCount = indexCount,
								  .clipRect = clip, .textureId = textureId, .z = z });
	}
}
