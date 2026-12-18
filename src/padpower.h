// Direct XInput and Bluetooth access, for the things SDL doesn't expose:
// which XInput slot (ring quadrant) a pad really has, and switching pads off.
#pragma once
#include <string>

// XInput button bits (XINPUT_GAMEPAD_*), without the guide button.
enum
{
	XI_DPAD_UP = 0x0001, XI_DPAD_DOWN = 0x0002, XI_DPAD_LEFT = 0x0004, XI_DPAD_RIGHT = 0x0008,
	XI_START = 0x0010, XI_BACK = 0x0020, XI_LTHUMB = 0x0040, XI_RTHUMB = 0x0080,
	XI_LSHOULDER = 0x0100, XI_RSHOULDER = 0x0200, XI_A = 0x1000, XI_B = 0x2000, XI_X = 0x4000, XI_Y = 0x8000,
};

// Reads the buttons held on XInput slot 0-3. False when nothing is in that slot.
bool XI_GetButtons( int slot, unsigned short *buttons );
// Asks Windows to switch off the wireless pad in XInput slot 0-3 (wired pads ignore it).
bool XI_PowerOff( int slot );
// Drops the Bluetooth link to a pad whose address is "aa-bb-cc-dd-ee-ff" (SDL's PS4/PS5 serial);
// DualShock 4 and DualSense pads switch themselves off when the link drops.
bool BT_Disconnect( const std::string &mac );
