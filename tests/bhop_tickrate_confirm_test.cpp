#include "../src/kz/mode/bhop_rules.h"
#include <cassert>
int main()
{
	using namespace KZ::bhop;
	TickrateConfirmation gate;
	assert(!gate.Select(100, 120.0, 10.0, 150));
	assert(!gate.Select(100, 120.0, 10.0, 150)); // One physical press cannot apply twice.
	assert(gate.Select(100, 120.0, 10.1, 151));
	assert(!gate.Select(128, 120.0, 11.0, 152));
	assert(!gate.Select(128, 120.5, 11.1, 153)); // Different run or restart.
	assert(!gate.Select(128, 120.5, 21.2, 154)); // Expired.
	assert(!gate.Select(100, 120.5, 21.3, 155)); // Different selection.
	assert(gate.Pending(100, 120.5, 21.3));
	gate.Clear(); // A closed picker cannot confirm later from a new picker.
	assert(!gate.Pending(100, 120.5, 21.3));
}
