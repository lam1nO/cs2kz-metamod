#include "kz/trigger/bhop_push_contacts.h"

#include <cassert>

using namespace KZ::bhop;

int main()
{
	PushContacts contacts;
	assert(contacts.BeginGap(22, 100));
	assert(!contacts.BeginGap(22, 100)); // once, even across input and world splits
	assert(!contacts.NativeStart(22)); // promote without duplicate I/O
	assert(!contacts.NativeStart(22)); // repeated callbacks stay one logical entry
	assert(!contacts.NativeTouch(22, 100));
	assert(contacts.NativeTouch(22, 101)); // steady overlapping push stays native
	assert(contacts.NativeEnd(22));
	assert(contacts.NativeStart(22)); // physical re-entry is a new contact
	assert(!contacts.BeginGap(22, 102));

	assert(contacts.BeginGap(23, 200));
	assert(!contacts.Find(23)->NeedsEnd(200, false));
	assert(contacts.Find(23)->NeedsEnd(201, false));
	assert(!contacts.Find(23)->NeedsEnd(201, true));
	assert(contacts.NativeEnd(23));
	assert(contacts.BeginGap(23, 203));
	contacts.Erase(23); // one-shot removes itself
	assert(!contacts.Find(23));
	assert(contacts.BeginGap(0x10017, 203)); // same index, new serial
	contacts.Clear();
	assert(!contacts.Find(0x10017));
}
