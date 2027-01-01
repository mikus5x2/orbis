#include "orbis.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdio>

namespace
{
	using namespace orbis;

	std::uint64_t fingerprint(const DrawData& data)
	{
		std::uint64_t hash = 14695981039346656037ull;
		auto mix = [&](std::uint64_t value) { hash = (hash ^ value) * 1099511628211ull; };
		auto point = [&](Vec2 v)
		{
			mix(std::bit_cast<std::uint32_t>(v.x));
			mix(std::bit_cast<std::uint32_t>(v.y));
		};
		for (const auto& cmd : data.commands)
		{
			mix(cmd.textureId);
			mix(cmd.indexCount);
			mix(cmd.z);
			point({ cmd.clipRect.x, cmd.clipRect.y });
			point({ cmd.clipRect.width, cmd.clipRect.height });
			for (std::size_t i = 0; i < cmd.indexCount; ++i)
			{
				const Vertex& vertex = data.vertices.at(data.indices.at(cmd.indexOffset + i));
				point(vertex.position);
				point(vertex.uv);
				mix(vertex.color);
			}
		}
		return hash;
	}

	template<class Scene>
	void run(const char* name, const Font& font, Scene scene)
	{
		Context ui;
		ui.setDisplaySize({ 1920, 1080 });
		ui.setMousePosition({ -1, -1 });
		ui.setAtlas({ 1 }, { 0.5f, 0.5f });
		ui.setFont(font, { 1 });
		Theme theme;
		theme.rounding.frame = 6;
		ui.setTheme(theme);
		std::array<double, 201> samples{};
		for (int frame = -20; frame < static_cast<int>(samples.size()); ++frame)
		{
			const auto start = std::chrono::steady_clock::now();
			ui.newFrame();
			scene(ui);
			ui.render();
			const auto end = std::chrono::steady_clock::now();
			if (frame >= 0)
				samples[frame] = std::chrono::duration<double, std::micro>(end - start).count();
		}
		std::sort(samples.begin(), samples.end());
		const auto& data = ui.drawData();
		std::printf("%-16s %9.2f %9.2f %9zu %9zu %6zu %016llx\n", name, samples[100], samples[190],
			data.vertices.size(), data.indices.size(), data.commands.size(),
			static_cast<unsigned long long>(fingerprint(data)));
	}

	orbis::Rect cell(int i)
	{
		return { (i % 40) * 48.0f, (i / 40) * 40.0f, 46, 34 };
	}
}

int main()
{
	using namespace orbis;
	Font font;
	font.lineHeight = 16;
	font.ascent = 12;
	for (std::uint32_t c = 32; c < 127; ++c)
		font.glyphs.push_back({ c, { (c - 32) / 128.0f, 0, 1.0f / 128, 1 }, {}, { 7, 14 }, 8 });
	const Color accent = Color::hex(0x7B8FCB);
	std::puts("scene            median_us    p95_us  vertices   indices   cmds fingerprint");
	run("idle", font, [](Context&) {});
	run("text", font, [&](Context& ui)
	{
		for (int i = 0; i < 1000; ++i)
			ui.text({ cell(i).x, cell(i).y }, "sample text", font, { 1 }, accent);
	});
	run("fills", font, [&](Context& ui)
	{
		for (int i = 0; i < 1000; ++i)
			ui.fillRect(cell(i), accent, 6);
	});
	run("outlines", font, [&](Context& ui)
	{
		for (int i = 0; i < 1000; ++i)
			ui.strokeRect(cell(i), accent, 1.5f, 6);
	});
	run("circles", font, [&](Context& ui)
	{
		for (int i = 0; i < 1000; ++i)
		{
			const Vec2 center{ cell(i).x + 20, cell(i).y + 18 };
			ui.fillCircle(center, 7, accent);
			ui.strokeCircle(center, 14, accent, 2);
		}
	});
	run("buttons", font, [](Context& ui)
	{
		for (int i = 0; i < 1000; ++i)
		{
			ui.setCursorPosition({ cell(i).x, cell(i).y });
			ui.pushId(i);
			ui.button({ 46, 34 }, "apply");
			ui.popId();
		}
	});
	run("windows", font, [](Context& ui)
	{
		for (int i = 0; i < 128; ++i)
		{
			ui.pushId(i);
			if (ui.beginWindow("window", { (i % 16) * 112.0f, (i / 16) * 110.0f, 120, 110 }))
				ui.endWindow();
			ui.popId();
		}
	});
	run("settings", font, [](Context& ui)
	{
		for (int i = 0; i < 64; ++i)
		{
			ui.setContentRegion({ (i % 8) * 240.0f, (i / 8) * 180.0f, 230, 180 });
			ui.pushId(i);
			bool enabled = true;
			int opacity = 50;
			int selection = 1;
			ui.beginSection("settings");
			ui.toggle("enabled", enabled);
			ui.sliderInt("opacity", opacity, 0, 100, "%");
			ui.combo("quality", selection, { "low", "medium", "high" });
			ui.endSection();
			ui.popId();
		}
	});
}
