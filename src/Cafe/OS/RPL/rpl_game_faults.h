#pragma once

struct RPLModule;

// Mends faults in a title's own code that a console hides and an emulator brings out.
// Called once a module is linked and before any of its code runs.
void RPLLoader_MendGameFaults(RPLModule* rpl);
