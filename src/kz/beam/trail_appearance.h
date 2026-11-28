#pragma once

#include <algorithm>
#include <cstdint>

namespace trailappearance
{
	inline constexpr char BeamColor[] = "beamTrailColor";
	inline constexpr char BeamWidth[] = "beamTrailWidth";
	inline constexpr char LeadColor[] = "leadTrailColor";
	inline constexpr char LeadGroundColor[] = "leadTrailGroundColor";
	inline constexpr char LeadAirColor[] = "leadTrailAirColor";
	inline constexpr char LeadWidth[] = "leadTrailWidth";
	inline constexpr std::int64_t MissingColor = -1;
	inline constexpr int WidthPresets[] = {50, 100, 200};
	inline constexpr int LastWidthPreset = 2;

	inline bool HasPersonalColor(std::int64_t packed)
	{
		return packed >= 0 && packed <= 0xffffffffLL && (packed & 0xff) == 0xff;
	}

	inline std::int64_t ResolveLeadColor(std::int64_t personal, std::int64_t legacy)
	{
		return personal == MissingColor ? legacy : personal;
	}

	inline int WidthPreset(double stored)
	{
		if (!(stored >= WidthPresets[0] && stored <= WidthPresets[LastWidthPreset]))
		{
			return 1;
		}
		if (stored < 75)
		{
			return 0;
		}
		return stored < 150 ? 1 : LastWidthPreset;
	}

	inline float WidthScale(double stored)
	{
		return WidthPresets[WidthPreset(stored)] / 100.f;
	}

	// Nominal full width of the particle core before tapering or perspective.
	inline float WidthDiameter(int preset, bool beam)
	{
		return (beam ? 1.3f : 1.f) * WidthScale(WidthPresets[preset]);
	}

	inline float ScaledRadiusOffset(float base, float offset, float scale, float minRadius, float maxRadius)
	{
		const float radius = std::clamp(base + offset, minRadius, maxRadius);
		return std::clamp(radius * scale, minRadius, maxRadius) - base;
	}
}
