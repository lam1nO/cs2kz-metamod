#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace KZ::hallcrosshair
{
	constexpr int MaxParts = 24;
	constexpr int MaxLayoutDimension = 1536;

	struct Settings
	{
		int style {7};
		float length {8};
		float thickness {2};
		float gap {4};
		int outline {1};
		int red {}, green {255}, blue {}, alpha {255};
		int outlineRed {}, outlineGreen {}, outlineBlue {}, outlineAlpha {255};
		float dynamicLimit {255};
		float splitDistance {3};
		float splitRatio {1};
		float innerAlpha {};
		float outerAlpha {1};
		float viewportScale {1.5f};
		bool dot {}, tStyle {}, recoil {true}, clientVisible {true};
	};

	struct Motion
	{
		float spread {};
		float shotFeedback {};
	};

	struct Part
	{
		int x, y, width, height, border, color, alpha;
		bool rounded, halfOutline;
		bool operator==(const Part &other) const
		{
			return x == other.x && y == other.y && width == other.width && height == other.height
				   && border == other.border && color == other.color && alpha == other.alpha
				   && rounded == other.rounded && halfOutline == other.halfOutline;
		}
	};

	struct Drawing
	{
		std::array<Part, MaxParts> parts {};
		int count {};
	};

	constexpr bool ShouldDraw(bool hideAll, bool hideCrosshair, bool alive)
	{
		return hideAll && !hideCrosshair && alive;
	}

	constexpr int QuantizeColor(int red, int green, int blue)
	{
		const auto nibble = [](int channel) { return (std::clamp(channel, 0, 255) + 8) / 17; };
		return (nibble(red) << 8) | (nibble(green) << 4) | nibble(blue);
	}

	inline Drawing Build(const Settings &settings, Motion motion)
	{
		Drawing drawing;
		if (!settings.clientVisible)
		{
			return drawing;
		}

		const int style = std::clamp(settings.style, 0, 9);
		const int length = static_cast<int>(std::clamp(settings.length, 0.0f, 255.0f));
		const int thickness = std::max(1, static_cast<int>(std::clamp(settings.thickness, 0.0f, 32.0f)));
		const int near = (thickness + 1) / 2;
		const int far = thickness / 2;
		const int baseGap = static_cast<int>(std::clamp(settings.gap, -10.0f, 128.0f));
		const float limit = std::clamp(settings.dynamicLimit, 0.0f, 255.0f);
		const int dynamic = static_cast<int>(std::clamp(motion.spread, 0.0f, limit));
		const int shot = static_cast<int>(std::clamp(motion.shotFeedback, 0.0f, limit));
		const int outlineNear = settings.outline != 0 ? 1 : 0;
		const int outlineFar = settings.outline == 1 ? 1 : 0;
		const int color = QuantizeColor(settings.red, settings.green, settings.blue);
		const int outlineColor = QuantizeColor(settings.outlineRed, settings.outlineGreen, settings.outlineBlue);
		const int alpha = std::clamp(settings.alpha, 0, 255);
		const int outlineAlpha = std::clamp(settings.outlineAlpha, 0, 255);

		const auto add = [&](int x, int y, int width, int height, int border, int rgb, int opacity, bool rounded, bool halfOutline) {
			if (width > 0 && height > 0 && opacity > 0 && drawing.count < MaxParts)
			{
				drawing.parts[drawing.count++] = {x, y, width, height, border, rgb, opacity, rounded, halfOutline};
			}
		};
		const auto shape = [&](int x, int y, int width, int height, int border, float opacity = 1.0f) {
			if (width <= 0 || height <= 0)
			{
				return;
			}
			const int outline = outlineNear + outlineFar;
			if (outline)
			{
				const int edgeAlpha = static_cast<int>(outlineAlpha * opacity);
				add(x - outlineNear, y - outlineNear, width + outline, height + outline,
					outlineNear, outlineColor, edgeAlpha, border > 0, outlineFar == 0);
				if (border > 0)
				{
					const int hollow = width - 2 * border;
					add(x + border, y + border, hollow, hollow, 1, outlineColor, edgeAlpha, true, outlineFar == 0);
				}
			}
			add(x, y, width, height, border, color, static_cast<int>(alpha * opacity), border > 0, false);
		};
		const auto cross = [&](int gap, int armLength, float opacity = 1.0f) {
			const int opposite = gap - thickness % 2;
			shape(-gap - armLength, -near, armLength, thickness, 0, opacity);
			shape(opposite, -near, armLength, thickness, 0, opacity);
			if (!settings.tStyle)
			{
				shape(-near, -gap - armLength, thickness, armLength, 0, opacity);
			}
			shape(-near, opposite, thickness, armLength, 0, opacity);
		};
		const auto ring = [&](int gap) {
			const int radius = std::max(gap, 1) + thickness;
			shape(-radius - thickness % 2, -radius - thickness % 2, 2 * radius, 2 * radius, std::max(1, thickness - 1));
		};

		switch (style)
		{
			case 0:
				cross(std::max(0, baseGap) + dynamic, length);
				break;
			case 1:
				ring(2 + dynamic);
				break;
			case 2:
			{
				const int gap = baseGap + 4 + std::min(dynamic, static_cast<int>(std::clamp(settings.splitDistance, 0.0f, 127.0f)));
				if (dynamic <= settings.splitDistance)
				{
					cross(gap, length);
					break;
				}
				const int outer = static_cast<int>(length * std::clamp(settings.splitRatio, 0.0f, 1.0f));
				const int inner = length - outer;
				cross(gap, inner, std::clamp(settings.innerAlpha, 0.0f, 1.0f));
				cross(baseGap + 4 + dynamic + inner, outer, std::clamp(settings.outerAlpha, 0.0f, 1.0f));
				break;
			}
			case 3:
				ring(baseGap);
				break;
			case 4:
				cross(std::max(0, baseGap), length);
				break;
			case 5:
				cross(std::max(0, baseGap) + shot, length);
				break;
			case 6:
				break;
			case 7:
				cross(std::max(0, baseGap), length);
				ring(std::max(0, baseGap - thickness) + dynamic);
				break;
			case 8:
			{
				const int gap = std::max(baseGap, 0);
				const int outer = -gap - thickness - (settings.dot ? thickness % 2 : 0);
				const int diameter = gap + thickness - outer;
				shape(outer, outer, diameter, thickness, 0);
				shape(outer, gap, diameter, thickness, 0);
				shape(outer, outer + thickness, thickness, diameter - 2 * thickness, 0);
				shape(gap, outer + thickness, thickness, diameter - 2 * thickness, 0);
				break;
			}
			case 9:
			{
				const int size = std::max(1, static_cast<int>(std::round(thickness * (1.0f - std::clamp(settings.splitRatio, 0.0f, 1.0f)))));
				const int gap = std::max(0, baseGap);
				const int left = -gap - size / 2;
				const int right = gap - size;
				shape(left, left, size, size, 0);
				shape(left, right, size, size, 0);
				shape(right, left, size, size, 0);
				shape(right, right, size, size, 0);
				break;
			}
		}
		if (settings.dot || style == 6)
		{
			shape(-near, -near, near + far, near + far, 0);
		}
		return drawing;
	}
}
