#pragma once

#include <cmath>
#include <initializer_list>

namespace KZ::bhop
{
	inline constexpr float FlatSeamNudge = 1.0f / 32.0f;

	// At a coplanar edge the downward and sideways contacts can tie. Give the
	// native solver the floor first only if the entire grounded path is clear.
	// Caller supplies a static-world side hit from a full player-hull sweep.
	template<class V, class T, class Sweep>
	bool FlatLandingSeam(const V &start, const V &end, const T &side, Sweep sweep)
	{
		const float height = side.m_vEndPos.z;
		if (side.m_bStartInSolid || !(side.m_flFraction > 0 && side.m_flFraction < 1)
			|| std::abs(side.m_vHitNormal.z) > 0.001f || !(start.z > height + FlatSeamNudge && end.z < height))
		{
			return false;
		}

		auto flatSupport = [&](const T &tr) {
			return !tr.m_bStartInSolid && tr.m_pEnt == side.m_pEnt && tr.m_flFraction > 0 && tr.m_flFraction < 1
				&& tr.m_vHitNormal.z >= 0.99999f && std::abs(tr.m_vEndPos.z - height) <= 1.0f / 256.0f;
		};
		V from = start, to = end;
		from.z -= FlatSeamNudge;
		to.z -= FlatSeamNudge;
		T result;
		sweep(from, to, result);
		if (!flatSupport(result))
			return false;

		for (V point : {start, end})
		{
			from = to = point;
			from.z = height + 1.0f;
			to.z = height - 1.0f;
			sweep(from, to, result);
			if (!flatSupport(result))
				return false;
		}

		from = start;
		to = end;
		from.z = to.z = height;
		sweep(from, to, result);
		return !result.m_bStartInSolid && result.m_flFraction == 1.0f;
	}
}
