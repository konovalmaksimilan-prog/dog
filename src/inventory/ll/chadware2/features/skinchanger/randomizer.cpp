#include "randomizer.h"

// Lootline's loadout randomizer is a menu feature and is not part of this port. The skin changer only asks whether a roll was
// requested (never) and flags respawns for it, so these are inert.
void Randomizer::RandomizeNow(int)
{
}

void Randomizer::RequestRandomize()
{
}

bool Randomizer::ConsumeRequest()
{
    return false;
}
