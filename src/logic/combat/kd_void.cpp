// Knockback Displace used to get a 6th Direction "Void" here, with its event slots switched to the Stitch-derived
// void handlers (src/logic/combat/void_displace.cpp). Knockback Displace is now a 1:1 port of OpenJade's KB Displace
// (src/logic/combat/knockback_displace.cpp), whose own Direction list is Left / Right / Void with Jade's void scan,
// so nothing is patched any more. The module manager still calls this once at start-up.
#include "slinky/newmod.h"

extern "C" void kd_void_patch() {}
