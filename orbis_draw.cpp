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

		using CornerTable = std::array<Vec2, kMaxPathPoints>;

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

		Index* appendIndices(DrawData& data, std::size_t count)
		{
			const auto start = data.indices.size();
			data.indices.resize(start + count);
			return data.indices.data() + start;
		}

		template<std::size_t N>
		void writeIndices(Index*& output, const Index (&indices)[N])
		{
			output = std::copy_n(indices, N, output);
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
			if (gradient.topLeft == gradient.topRight && gradient.bottomLeft == gradient.bottomRight)
				return lerpColor(gradient.topLeft, gradient.bottomLeft, v);
			if (gradient.topLeft == gradient.bottomLeft && gradient.topRight == gradient.bottomRight)
				return lerpColor(gradient.topLeft, gradient.topRight, u);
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
					const int stride = count + 1;
					auto& table = result[count];
					for (int i = 0; i <= count; ++i)
					{
						const float angle = kPi * 0.5f * static_cast<float>(i) / static_cast<float>(count);
						const float x = std::cos(angle);
						const float y = std::sin(angle);
						table[i] = { -x, -y };
						table[stride + i] = { y, -x };
						table[2 * stride + i] = { x, y };
						table[3 * stride + i] = { -y, x };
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

		struct RoundedPath
		{
			float radius;
			Vec2 centers[4];

			RoundedPath(Rect rect, float rounding, float inset)
			{
				const float width = rect.width - inset * 2;
				const float height = rect.height - inset * 2;
				radius = std::clamp(rounding - inset, 0.0f, std::min(width, height) * 0.5f);
				const float x = rect.x + inset;
				const float y = rect.y + inset;
				centers[0] = { x + radius, y + radius };
				centers[1] = { x + width - radius, y + radius };
				centers[2] = { x + width - radius, y + height - radius };
				centers[3] = { x + radius, y + height - radius };
			}

			Vec2 point(int corner, Vec2 direction) const
			{
				return centers[corner] + direction * radius;
			}
		};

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

		constexpr auto roundedFillIndices = []
		{
			std::array<Index, kMaxPathPoints * 9> result{};
			for (Index i = 0; i < kMaxPathPoints; ++i)
			{
				const Index a = 1 + i * 2;
				const Index b = a + 2;
				const Index face[]{ 0, a, b, a, a + 1, b, b, a + 1, b + 1 };
				std::copy_n(face, 9, result.data() + i * 9);
			}
			return result;
		}();

		template <typename ColorAt>
		void addRoundedRectFillImpl(DrawData& data, Rect rect, float rounding, Vec2 whiteUv, ColorAt colorAt)
		{
			const float smallest = std::min(rect.width, rect.height);
			const float half = std::min(smallest, kAaSize) * 0.5f;
			const int cornerSegments = roundedRectSegments(rounding + half);
			const CornerTable& table = cornerTable(cornerSegments);

			const RoundedPath contour(rect, rounding, half);
			const RoundedPath fringe(rect, rounding, -half);
			const int stride = cornerSegments + 1;
			const int count = 4 * stride;
			const Vec2 center{ rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f };
			const auto base = static_cast<std::uint32_t>(data.vertices.size());
			data.vertices.resize(data.vertices.size() + 1 + count * 2);
			Vertex* vertex = data.vertices.data() + base;
			*vertex++ = { center, whiteUv, colorAt(center) };

			for (int corner = 0; corner < 4; ++corner)
			{
				for (int i = 0; i < stride; ++i)
				{
					const Vec2 direction = table[corner * stride + i];
					const Vec2 point = contour.point(corner, direction);
					const auto color = colorAt(point);
					*vertex++ = { point, whiteUv, color };
					*vertex++ = { fringe.point(corner, direction), whiteUv, color & 0x00FFFFFFu };
				}
			}

			const int size = count * 9;
			Index* output = appendIndices(data, size);
			for (int i = 0; i < size - 9; ++i)
				output[i] = roundedFillIndices[i] + base;
			output += size - 9;
			const Index last = base + count * 2 - 1;
			const Index first = base + 1;
			writeIndices(output, { base, last, first, last, last + 1, first, first, last + 1, first + 1 });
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
			const bool thin = innerOpaqueInset == half;
			const Index lanes = thin ? 3 : 4;
			const CornerTable& table = cornerTable(cornerSegments);

			const RoundedPath outerFringe(rect, rounding, -half);
			const RoundedPath outer(rect, rounding, half);
			const RoundedPath inner(rect, rounding, innerOpaqueInset);
			const RoundedPath innerFringe(rect, rounding, innerFeatherInset);
			const int stride = cornerSegments + 1;
			const int count = 4 * stride;
			const auto base = static_cast<Index>(data.vertices.size());
			for (int corner = 0; corner < 4; ++corner)
			{
				for (int i = 0; i < stride; ++i)
				{
					const Vec2 direction = table[corner * stride + i];
					const Vec2 a = outer.point(corner, direction);
					const Vec2 b = thin ? a : inner.point(corner, direction);
					const auto outerColor = colorAt(a);
					const auto innerColor = thin ? outerColor : colorAt(b);
					addVertex(data, outerFringe.point(corner, direction), whiteUv, outerColor & 0x00FFFFFFu);
					addVertex(data, a, whiteUv, outerColor);
					if (!thin)
						addVertex(data, b, whiteUv, innerColor);
					addVertex(data, innerFringe.point(corner, direction), whiteUv, innerColor & 0x00FFFFFFu);
				}
			}

			Index* output = appendIndices(data, count * (lanes - 1) * 6);
			for (Index lane = 0; lane + 1 < lanes; ++lane)
			{
				for (int i = 0; i < count; ++i)
				{
					const Index a = base + lane + i * lanes;
					const Index b = i + 1 == count ? base + lane : a + lanes;
					writeIndices(output, { a, a + 1, b, b, a + 1, b + 1 });
				}
			}
		}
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

	static void addGrid(DrawData& data, float left, float top, float right, float bottom,
		float insetX, float insetY, Rect uv, std::uint32_t color, bool center)
	{
		const Index base = static_cast<Index>(data.vertices.size());
		data.vertices.resize(data.vertices.size() + 16);
		auto* out = data.vertices.data() + base;
		const auto row = [&](float y, float v)
		{
			*out++ = { { left, y }, { uv.x, v }, color };
			*out++ = { { left + insetX, y }, { uv.right(), v }, color };
			*out++ = { { right - insetX, y }, { uv.right(), v }, color };
			*out++ = { { right, y }, { uv.x, v }, color };
		};
		row(top, uv.y);
		row(top + insetY, uv.bottom());
		row(bottom - insetY, uv.bottom());
		row(bottom, uv.y);

		static constexpr Index grid[]{
			0, 1, 5, 0, 5, 4, 1, 2, 6, 1, 6, 5, 2, 3, 7, 2, 7, 6,
			4, 5, 9, 4, 9, 8, 6, 7, 11, 6, 11, 10,
			8, 9, 13, 8, 13, 12, 9, 10, 14, 9, 14, 13, 10, 11, 15, 10, 15, 14,
			5, 6, 10, 5, 10, 9
		};
		const std::size_t count = center ? 54 : 48;
		const auto start = data.indices.size();
		data.indices.resize(start + count);
		for (std::size_t i = 0; i < count; ++i)
			data.indices[start + i] = base + grid[i];
	}

	void addCornerGrid(DrawData& data, Rect rect, Rect atlas, std::uint32_t color, int radius)
	{
		const float inset = radius + 0.5f;
		const int column = cornerColumn(radius);
		const Rect uv{ atlas.x + column * atlas.width, atlas.y, inset * atlas.width, inset * atlas.height };
		addGrid(data, rect.x, rect.y, rect.right(), rect.bottom(), inset, inset, uv, color, true);
	}

	void addShadow(DrawData& data, Rect rect, Rect uv, std::uint32_t color, float radius, Vec2 offset)
	{
		const float left = rect.x + offset.x;
		const float top = rect.y + offset.y;
		const float insetX = std::min(radius, rect.width * 0.5f);
		const float insetY = std::min(radius, rect.height * 0.5f);
		const bool exposed = std::abs(offset.x) > insetX || std::abs(offset.y) > insetY;
		addGrid(data, left - radius, top - radius, left + rect.width + radius, top + rect.height + radius,
			insetX + radius, insetY + radius, uv, color, exposed);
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
		Index* output = appendIndices(data, segments * 9);
		for (int i = 0; i < segments; ++i)
		{
			const std::uint32_t next = static_cast<Index>(i + 1 == segments ? 0 : i + 1);
			const std::uint32_t c0 = contourBase + static_cast<std::uint32_t>(i);
			const std::uint32_t c1 = contourBase + next;
			const std::uint32_t o0 = outerBase + static_cast<std::uint32_t>(i);
			const std::uint32_t o1 = outerBase + next;
			writeIndices(output, { baseVertex, c0, c1, c0, c1, o1, c0, o1, o0 });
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

		Index* output = appendIndices(data, segments * 18);
		for (int i = 0; i < segments; ++i)
		{
			const std::uint32_t current = baseVertex + static_cast<std::uint32_t>(i) * 4;
			const std::uint32_t next = baseVertex + static_cast<Index>(i + 1 == segments ? 0 : i + 1) * 4;

			writeIndices(output, {
				current, next, next + 1, current, next + 1, current + 1,
				current + 1, next + 1, next + 2, current + 1, next + 2, current + 2,
				current + 2, next + 2, next + 3, current + 2, next + 3, current + 3
			});
		}
	}

}
