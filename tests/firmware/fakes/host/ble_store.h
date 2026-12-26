// Fake NimBLE bond store: counts how many times the sketch cleared it.
#pragma once
namespace fake { extern int bond_store_clears; }
inline int ble_store_clear(void) { fake::bond_store_clears++; return 0; }
