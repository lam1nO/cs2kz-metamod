#include "../src/kz/mappingapi/bhop_named_zones.h"

#include <cassert>

int main()
{
	using namespace KZ::bhop;
	assert(ParseNamedZone("[PR#]map_start", 100).type == NamedZone::Start);
	assert(ParseNamedZone("map_end", 100).type == NamedZone::End);
	assert(ParseNamedZone("[PR#]map_cp_3", 100).number == 3);
	assert(ParseNamedZone("map_cp20", 100).number == 20);
	for (const auto name : {"map_start_extra", "stage2_start", "map_cp", "map_cp0", "map_cp2a", "map_cp101", "map_cp9999999999"})
		assert(ParseNamedZone(name, 100).type == NamedZone::None);
}
