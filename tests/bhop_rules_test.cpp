#include "kz/mode/bhop_rules.h"

#include <cassert>
#include <cmath>

using namespace KZ::bhop;

int main()
{
	assert(ParseTickrate("100") == 100);
	assert(ParseTickrate("128") == 128);
	assert(ParseTickrate("100.0") == 0);
	assert(TickrateForMode("BHOP100") == 100);
	assert(TickrateForMode("BHOP128") == 128);
	assert(TickrateForMode("KZT") == 0);

	for (int rate : {100, 128})
	{
		const Grid grid(rate);
		for (int block = 0; block < 1000; ++block)
		{
			int count = 0;
			for (int tick = block * 16; tick < (block + 1) * 16; ++tick)
			{
				const auto base = tick * UnitsPerWorldTick;
				for (auto mark = grid.NextAfter(base); mark <= base + UnitsPerWorldTick; mark += grid.step)
				{
					const auto fraction = (Grid::Deadline(mark) - tick / 64.0) * 64.0;
					assert(grid.IsBoundary(tick, fraction));
					assert(grid.Window(tick, fraction) == mark / grid.step);
					++count;
				}
			}
			assert(count == rate / 4);
		}
	}

	for (int seconds : {32, 64, 256, 4096, 14400})
	{
		for (int rate : {100, 128})
		{
			const Grid grid(rate);
			for (auto window = seconds * rate; window < (seconds + 1) * rate; ++window)
			{
				const double time = Grid::Deadline(window * grid.step);
				const auto tick = static_cast<std::int64_t>(std::floor(time * 64));
				const auto fraction = time * 64 - tick;
				assert(grid.IsBoundary(tick, fraction));
				assert(grid.Window(tick, fraction) == window);
				assert(grid.Window(tick, fraction - 0.001) == window - 1);
			}
		}
	}

	const Grid css(100);
	assert(css.IsBoundary(0, 0.64));
	assert(!css.IsBoundary(1, 0.0)); // the 10–20 ms step straddles this world tick
	assert(css.IsBoundary(1, 0.28));
	assert(css.Window(0, 0.64) == css.Window(1, 0.0));
	assert(css.Window(1, 0.28) == css.Window(0, 0.64) + 1);
	assert(css.BoundariesInside(0, 0.0, 1.0) == 1);
	assert(css.BoundariesInside(0, 0.0, 0.64) == 0);
	assert(css.BoundariesInside(0, 0.64001, 1.0) == 0);
	assert(std::abs(ElapsedSeconds(123.25, 188.5) - 65.25 / 64.0) < 1e-12);
}
