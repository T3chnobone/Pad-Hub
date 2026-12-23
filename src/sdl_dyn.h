// Minimal runtime binding to SDL2.dll (2.24 or newer, built against 2.30.12).
// No SDL headers or import library are needed: every function is looked up
// with GetProcAddress, the same way the GoldenEye: Source split screen mod does.
#pragma once
#include <stdint.h>

typedef uint8_t Uint8;
typedef int16_t Sint16;
typedef uint16_t Uint16;
typedef int32_t Sint32;
typedef uint32_t Uint32;
typedef int SDL_bool;

struct SDL_Window;
struct SDL_Renderer;
struct SDL_Texture;
struct SDL_Surface;
struct _SDL_GameController;
struct _SDL_Joystick;
typedef _SDL_GameController SDL_GameController;
typedef _SDL_Joystick SDL_Joystick;
typedef Sint32 SDL_JoystickID;

struct SDL_Rect { int x, y, w, h; };
struct SDL_FPoint { float x, y; };
struct SDL_FRect { float x, y, w, h; };
struct SDL_Color { Uint8 r, g, b, a; };
struct SDL_Vertex { SDL_FPoint position; SDL_Color color; SDL_FPoint tex_coord; };
struct SDL_JoystickGUID { Uint8 data[16]; };

union SDL_Event
{
	Uint32 type;
	struct { Uint32 type, timestamp, windowID; Uint8 event, p1, p2, p3; Sint32 data1, data2; } window;
	struct { Uint32 type, timestamp, windowID, which, state; Sint32 x, y, xrel, yrel; } motion;
	struct { Uint32 type, timestamp, windowID, which; Uint8 button, state, clicks, pad; Sint32 x, y; } button;
	struct { Uint32 type, timestamp, windowID, which; Sint32 x, y; Uint32 direction; float preciseX, preciseY; Sint32 mouseX, mouseY; } wheel;
	struct { Uint32 type, timestamp, windowID; Uint8 state, repeat, p2, p3; Sint32 scancode, sym; Uint16 mod; Uint32 unused; } key;
	struct { Uint32 type, timestamp, windowID; char text[ 32 ]; } text;
	struct { Uint32 type, timestamp; Sint32 which; } cdevice;
	struct { Uint32 type, timestamp; Sint32 which; Uint8 button, state, p1, p2; } cbutton;
	struct { Uint32 type, timestamp; Sint32 which; Uint8 axis, p1, p2, p3; Sint16 value; Uint16 p4; } caxis;
	Uint8 padding[56];
};

enum
{
	SDL_INIT_VIDEO = 0x20, SDL_INIT_JOYSTICK = 0x200, SDL_INIT_GAMECONTROLLER = 0x2000, SDL_INIT_EVENTS = 0x4000,

	SDL_QUIT = 0x100, SDL_WINDOWEVENT = 0x200, SDL_KEYDOWN = 0x300, SDL_TEXTINPUT = 0x303,
	SDL_MOUSEMOTION = 0x400, SDL_MOUSEBUTTONDOWN = 0x401, SDL_MOUSEBUTTONUP = 0x402, SDL_MOUSEWHEEL = 0x403,
	SDL_CONTROLLERAXISMOTION = 0x650, SDL_CONTROLLERBUTTONDOWN = 0x651, SDL_CONTROLLERBUTTONUP = 0x652,
	SDL_CONTROLLERDEVICEADDED = 0x653, SDL_CONTROLLERDEVICEREMOVED = 0x654, SDL_CONTROLLERDEVICEREMAPPED = 0x655,

	SDL_WINDOWEVENT_CLOSE = 14,

	SDL_WINDOW_HIDDEN = 0x8, SDL_WINDOW_INPUT_FOCUS = 0x200, SDL_WINDOW_FULLSCREEN_DESKTOP = 0x1001, SDL_WINDOW_RESIZABLE = 0x20, SDL_WINDOW_SHOWN = 0x4,
	SDL_WINDOWPOS_CENTERED = 0x2FFF0000,
	SDL_RENDERER_ACCELERATED = 2, SDL_RENDERER_PRESENTVSYNC = 4,
	SDL_BLENDMODE_BLEND = 1,
	SDL_PIXELFORMAT_ARGB8888 = 0x16362004,
	SDL_TEXTUREACCESS_STATIC = 0,

	SDL_BUTTON_LEFT = 1,
};

// SDL_GameControllerType
enum
{
	PADTYPE_UNKNOWN = 0, PADTYPE_XBOX360 = 1, PADTYPE_XBOXONE = 2, PADTYPE_PS3 = 3, PADTYPE_PS4 = 4,
	PADTYPE_SWITCH_PRO = 5, PADTYPE_VIRTUAL = 6, PADTYPE_PS5 = 7, PADTYPE_LUNA = 8, PADTYPE_STADIA = 9,
	PADTYPE_SHIELD = 10, PADTYPE_JOYCON_L = 11, PADTYPE_JOYCON_R = 12, PADTYPE_JOYCON_PAIR = 13,
};

// name, return type, arguments, required?
#define PADHUB_SDL_FUNCS(X) \
	X( SDL_SetHint, SDL_bool, ( const char *, const char * ), 1 ) \
	X( SDL_Init, int, ( Uint32 ), 1 ) \
	X( SDL_Quit, void, ( void ), 1 ) \
	X( SDL_GetError, const char *, ( void ), 1 ) \
	X( SDL_GetVersion, void, ( Uint8 * ), 1 ) \
	X( SDL_PollEvent, int, ( SDL_Event * ), 1 ) \
	X( SDL_WaitEventTimeout, int, ( SDL_Event *, int ), 1 ) \
	X( SDL_GetTicks, Uint32, ( void ), 1 ) \
	X( SDL_CreateWindow, SDL_Window *, ( const char *, int, int, int, int, Uint32 ), 1 ) \
	X( SDL_DestroyWindow, void, ( SDL_Window * ), 1 ) \
	X( SDL_ShowWindow, void, ( SDL_Window * ), 1 ) \
	X( SDL_HideWindow, void, ( SDL_Window * ), 1 ) \
	X( SDL_RaiseWindow, void, ( SDL_Window * ), 1 ) \
	X( SDL_SetWindowFullscreen, int, ( SDL_Window *, Uint32 ), 1 ) \
	X( SDL_RestoreWindow, void, ( SDL_Window * ), 1 ) \
	X( SDL_GetWindowFlags, Uint32, ( SDL_Window * ), 1 ) \
	X( SDL_GetWindowID, Uint32, ( SDL_Window * ), 1 ) \
	X( SDL_SetWindowMinimumSize, void, ( SDL_Window *, int, int ), 1 ) \
	X( SDL_SetWindowIcon, void, ( SDL_Window *, SDL_Surface * ), 0 ) \
	X( SDL_CreateRGBSurfaceWithFormatFrom, SDL_Surface *, ( void *, int, int, int, int, Uint32 ), 0 ) \
	X( SDL_FreeSurface, void, ( SDL_Surface * ), 0 ) \
	X( SDL_CreateRenderer, SDL_Renderer *, ( SDL_Window *, int, Uint32 ), 1 ) \
	X( SDL_DestroyRenderer, void, ( SDL_Renderer * ), 1 ) \
	X( SDL_GetRendererOutputSize, int, ( SDL_Renderer *, int *, int * ), 1 ) \
	X( SDL_SetRenderDrawColor, int, ( SDL_Renderer *, Uint8, Uint8, Uint8, Uint8 ), 1 ) \
	X( SDL_SetRenderDrawBlendMode, int, ( SDL_Renderer *, int ), 1 ) \
	X( SDL_RenderClear, int, ( SDL_Renderer * ), 1 ) \
	X( SDL_RenderFillRect, int, ( SDL_Renderer *, const SDL_Rect * ), 1 ) \
	X( SDL_RenderDrawRect, int, ( SDL_Renderer *, const SDL_Rect * ), 1 ) \
	X( SDL_RenderCopy, int, ( SDL_Renderer *, SDL_Texture *, const SDL_Rect *, const SDL_Rect * ), 1 ) \
	X( SDL_RenderCopyF, int, ( SDL_Renderer *, SDL_Texture *, const SDL_Rect *, const SDL_FRect * ), 1 ) \
	X( SDL_RenderGeometry, int, ( SDL_Renderer *, SDL_Texture *, const SDL_Vertex *, int, const int *, int ), 1 ) \
	X( SDL_RenderSetClipRect, int, ( SDL_Renderer *, const SDL_Rect * ), 1 ) \
	X( SDL_RenderSetScale, int, ( SDL_Renderer *, float, float ), 1 ) \
	X( SDL_RenderPresent, void, ( SDL_Renderer * ), 1 ) \
	X( SDL_RenderReadPixels, int, ( SDL_Renderer *, const SDL_Rect *, Uint32, void *, int ), 1 ) \
	X( SDL_CreateTexture, SDL_Texture *, ( SDL_Renderer *, Uint32, int, int, int ), 1 ) \
	X( SDL_UpdateTexture, int, ( SDL_Texture *, const SDL_Rect *, const void *, int ), 1 ) \
	X( SDL_SetTextureBlendMode, int, ( SDL_Texture *, int ), 1 ) \
	X( SDL_SetTextureAlphaMod, int, ( SDL_Texture *, Uint8 ), 1 ) \
	X( SDL_SetTextureColorMod, int, ( SDL_Texture *, Uint8, Uint8, Uint8 ), 1 ) \
	X( SDL_DestroyTexture, void, ( SDL_Texture * ), 1 ) \
	X( SDL_NumJoysticks, int, ( void ), 1 ) \
	X( SDL_IsGameController, SDL_bool, ( int ), 1 ) \
	X( SDL_GameControllerOpen, SDL_GameController *, ( int ), 1 ) \
	X( SDL_GameControllerClose, void, ( SDL_GameController * ), 1 ) \
	X( SDL_GameControllerGetAttached, SDL_bool, ( SDL_GameController * ), 1 ) \
	X( SDL_GameControllerGetJoystick, SDL_Joystick *, ( SDL_GameController * ), 1 ) \
	X( SDL_GameControllerFromInstanceID, SDL_GameController *, ( SDL_JoystickID ), 1 ) \
	X( SDL_JoystickInstanceID, SDL_JoystickID, ( SDL_Joystick * ), 1 ) \
	X( SDL_JoystickGetGUID, SDL_JoystickGUID, ( SDL_Joystick * ), 1 ) \
	X( SDL_JoystickGetGUIDString, void, ( SDL_JoystickGUID, char *, int ), 1 ) \
	X( SDL_JoystickCurrentPowerLevel, int, ( SDL_Joystick * ), 1 ) \
	X( SDL_GameControllerName, const char *, ( SDL_GameController * ), 1 ) \
	X( SDL_GameControllerGetType, int, ( SDL_GameController * ), 1 ) \
	X( SDL_GameControllerGetPlayerIndex, int, ( SDL_GameController * ), 1 ) \
	X( SDL_GameControllerGetButton, Uint8, ( SDL_GameController *, int ), 1 ) \
	X( SDL_GameControllerSetPlayerIndex, void, ( SDL_GameController *, int ), 1 ) \
	X( SDL_GameControllerGetVendor, Uint16, ( SDL_GameController * ), 1 ) \
	X( SDL_GameControllerGetProduct, Uint16, ( SDL_GameController * ), 1 ) \
	X( SDL_GameControllerGetSerial, const char *, ( SDL_GameController * ), 1 ) \
	X( SDL_GameControllerPath, const char *, ( SDL_GameController * ), 0 ) \
	X( SDL_GameControllerHasLED, SDL_bool, ( SDL_GameController * ), 1 ) \
	X( SDL_GameControllerSetLED, int, ( SDL_GameController *, Uint8, Uint8, Uint8 ), 1 ) \
	X( SDL_GameControllerRumble, int, ( SDL_GameController *, Uint16, Uint16, Uint32 ), 1 ) \
	X( SDL_StartTextInput, void, ( void ), 1 ) \
	X( SDL_StopTextInput, void, ( void ), 1 )

#define PADHUB_SDL_DECL( name, ret, args, req ) typedef ret ( __cdecl *name##_fn ) args; extern name##_fn name;
PADHUB_SDL_FUNCS( PADHUB_SDL_DECL )
#undef PADHUB_SDL_DECL

// Loads SDL2.dll from the exe folder. Returns false and fills err when it can't.
bool SDLDyn_Load( char *err, int errLen );
