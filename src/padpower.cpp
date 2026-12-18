#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include "padpower.h"
#include "log.h"

// ---------------------------------------------------------------------------
// XInput (loaded at runtime; no headers or import library needed)
// ---------------------------------------------------------------------------
struct XIGamepad { WORD wButtons; BYTE bLeftTrigger, bRightTrigger; SHORT sThumbLX, sThumbLY, sThumbRX, sThumbRY; };
struct XIState { DWORD dwPacketNumber; XIGamepad Gamepad; };
typedef DWORD ( WINAPI *XInputGetState_fn )( DWORD, XIState * );
typedef DWORD ( WINAPI *XInputPowerOff_fn )( DWORD );

static XInputGetState_fn s_getState = nullptr;
static XInputPowerOff_fn s_powerOff = nullptr;

static void XI_Load()
{
	static bool tried = false;
	if ( tried ) return;
	tried = true;
	const wchar_t *dlls[] = { L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll" };
	for ( const wchar_t *d : dlls )
	{
		HMODULE lib = LoadLibraryW( d );
		if ( !lib ) continue;
		if ( !s_getState ) s_getState = ( XInputGetState_fn )GetProcAddress( lib, "XInputGetState" );
		// Undocumented XInputPowerOffController, exported by ordinal 103 (xinput1_3 / 1_4).
		if ( !s_powerOff ) s_powerOff = ( XInputPowerOff_fn )GetProcAddress( lib, ( LPCSTR )103 );
		if ( s_getState && s_powerOff ) break;
	}
	if ( !s_getState ) Log( "XInput not available: Xbox ring quadrants can't be read" );
}

bool XI_GetButtons( int slot, unsigned short *buttons )
{
	XI_Load();
	if ( !s_getState || slot < 0 || slot > 3 ) return false;
	XIState st = {};
	if ( s_getState( ( DWORD )slot, &st ) != ERROR_SUCCESS ) return false;
	if ( buttons ) *buttons = st.Gamepad.wButtons & 0xF3FF;   // drop guide / unused bits
	return true;
}

bool XI_PowerOff( int slot )
{
	XI_Load();
	if ( !s_powerOff || slot < 0 || slot > 3 ) return false;
	return s_powerOff( ( DWORD )slot ) == ERROR_SUCCESS;
}

// ---------------------------------------------------------------------------
// Bluetooth (bthprops.cpl, loaded at runtime)
// ---------------------------------------------------------------------------
struct BtFindRadioParams { DWORD dwSize; };
typedef HANDLE ( WINAPI *BtFindFirstRadio_fn )( const BtFindRadioParams *, HANDLE * );
typedef BOOL ( WINAPI *BtFindNextRadio_fn )( HANDLE, HANDLE * );
typedef BOOL ( WINAPI *BtFindRadioClose_fn )( HANDLE );

// CTL_CODE( FILE_DEVICE_BLUETOOTH, BTH_IOCTL_BASE + 0x03, METHOD_BUFFERED, FILE_ANY_ACCESS )
static const DWORD kIoctlBthDisconnectDevice = 0x41000C;

bool BT_Disconnect( const std::string &mac )
{
	unsigned int b[ 6 ];
	if ( sscanf( mac.c_str(), "%2x%*1[-:]%2x%*1[-:]%2x%*1[-:]%2x%*1[-:]%2x%*1[-:]%2x", &b[ 0 ], &b[ 1 ], &b[ 2 ], &b[ 3 ], &b[ 4 ], &b[ 5 ] ) != 6 )
		return false;
	unsigned long long addr = 0;
	for ( int i = 0; i < 6; ++i ) addr = ( addr << 8 ) | ( b[ i ] & 0xFF );
	if ( !addr ) return false;

	static HMODULE lib = LoadLibraryW( L"bthprops.cpl" );
	if ( !lib ) return false;
	auto findFirst = ( BtFindFirstRadio_fn )GetProcAddress( lib, "BluetoothFindFirstRadio" );
	auto findNext = ( BtFindNextRadio_fn )GetProcAddress( lib, "BluetoothFindNextRadio" );
	auto findClose = ( BtFindRadioClose_fn )GetProcAddress( lib, "BluetoothFindRadioClose" );
	if ( !findFirst || !findNext || !findClose ) return false;

	BtFindRadioParams params = { sizeof( params ) };
	HANDLE radio = nullptr;
	HANDLE find = findFirst( &params, &radio );
	if ( !find ) return false;
	bool ok = false;
	do
	{
		DWORD got = 0;
		if ( DeviceIoControl( radio, kIoctlBthDisconnectDevice, &addr, sizeof( addr ), nullptr, 0, &got, nullptr ) ) ok = true;
		CloseHandle( radio );
		radio = nullptr;
	} while ( !ok && findNext( find, &radio ) );
	if ( radio ) CloseHandle( radio );
	findClose( find );
	return ok;
}
