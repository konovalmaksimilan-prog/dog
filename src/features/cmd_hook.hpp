#pragma once

namespace cmdhook {

// Swaps CCSGOInput vtable[25] (the command stage that receives the freshly built CUserCmd) for our detour.
bool install();

} // namespace cmdhook
