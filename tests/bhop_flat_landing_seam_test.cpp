#include "kz/mode/bhop_flat_landing_seam.h"
#include <cassert>

struct Vec { float x, y, z; };
struct Trace
{
	bool m_bStartInSolid;
	float m_flFraction;
	Vec m_vHitNormal, m_vEndPos;
	int m_pEnt;
};

int main()
{
	// CS2 2000950, bhop_tran: at y=1024 the vertical triangle terminates at the top surface.
	const Vec start {8928, 1004, -1724}, end {8928, 1012, -1732};
	const Trace wall {false, 0.49609375f, {0, -1, 0}, {8928, 1007.96875f, -1727.96875f}, 1};
	const Trace floor {false, 0.4921875f, {0, 0, 1}, {8928, 1007.9375f, -1727.96875f}, 1};
	const Trace clear {false, 1, {}, {}, 0};
	for (int failure = 0; failure <= 7; ++failure)
	{
		auto query = [&](Vec a, Vec b)
		{
			if (a.y != b.y && a.z != b.z)
			{
				assert(a.z == start.z - 0.03125f && b.z == end.z - 0.03125f);
				return failure == 1 ? wall : floor;
			}
			if (a.y == b.y && b.z < a.z)
			{
				Trace support = floor;
				if (failure == 2 && b.y == end.y) return clear;
				if (failure == 3 && b.y == start.y) support.m_vEndPos.z += 0.5f;
				if (failure == 4) support.m_pEnt = 2;
				if (failure == 5) support.m_bStartInSolid = true;
				if (failure == 6) support.m_vHitNormal = {0, 0.6f, 0.8f};
				return support;
			}
			assert(a.z == b.z && a.y == start.y && b.y == end.y);
			return failure == 7 ? wall : clear;
		};
		auto sweep = [&](Vec a, Vec b, Trace &result) { result = query(a, b); };
		assert(KZ::bhop::FlatLandingSeam(start, end, wall, sweep) == (failure == 0));
	}
	auto unexpected = [](Vec, Vec, Trace &) { assert(false); };
	assert(!KZ::bhop::FlatLandingSeam(end, start, wall, unexpected));
	assert(!KZ::bhop::FlatLandingSeam(start, end, floor, unexpected));
}
