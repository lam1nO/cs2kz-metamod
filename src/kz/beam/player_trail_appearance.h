#pragma once

#include "trail_appearance.h"
#include "kz/option/kz_option.h"

inline Color TrailColorOr(i64 packed, Color fallback)
{
	if (!trailappearance::HasPersonalColor(packed))
	{
		return fallback;
	}
	return Color((packed >> 24) & 0xff, (packed >> 16) & 0xff, (packed >> 8) & 0xff, 255);
}

struct PlayerTrailAppearance
{
	i64 color;
	f32 scale;

	Color ColorOr(Color fallback) const
	{
		return TrailColorOr(color, fallback);
	}
};

inline PlayerTrailAppearance ReadPlayerTrailAppearance(KZOptionService &options, const char *colorKey, const char *widthKey)
{
	return {options.GetPreferenceInt(colorKey), trailappearance::WidthScale(options.GetPreferenceFloat(widthKey, 100))};
}

inline i64 ReadLeadTrailColor(KZOptionService &options, const char *colorKey)
{
	return trailappearance::ResolveLeadColor(options.GetPreferenceInt(colorKey, trailappearance::MissingColor),
											options.GetPreferenceInt(trailappearance::LeadColor));
}

inline Color DefaultLeadTrailColor(bool onGround)
{
	return onGround ? Color(80, 220, 120, 255) : Color(90, 170, 255, 255);
}
