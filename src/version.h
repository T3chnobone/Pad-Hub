// Pad Hub's version. Release builds get it from CMake (-DPADHUB_VERSION=1.2.3, set from the
// git tag by the release workflow); local builds are "0.1.0".
#pragma once
#ifndef PADHUB_VERSION
#define PADHUB_VERSION "0.1.0"
#endif
