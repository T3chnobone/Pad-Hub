#include "sdl_dyn.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>

#define PADHUB_SDL_DEF( name, ret, args, req ) name##_fn name = NULL;
PADHUB_SDL_FUNCS( PADHUB_SDL_DEF )
#undef PADHUB_SDL_DEF

bool SDLDyn_Load( char *err, int errLen )
{
	wchar_t path[ MAX_PATH ];
	GetModuleFileNameW( NULL, path, MAX_PATH );
	wchar_t *slash = wcsrchr( path, L'\\' );
	if ( slash ) slash[ 1 ] = 0;
	wcscat_s( path, L"SDL2.dll" );

	HMODULE lib = LoadLibraryW( path );
	if ( !lib )
		lib = LoadLibraryW( L"SDL2.dll" );
	if ( !lib )
	{
		_snprintf_s( err, errLen, _TRUNCATE, "SDL2.dll was not found next to pad-hub.exe." );
		return false;
	}

#define PADHUB_SDL_GET( name, ret, args, req ) \
	name = ( name##_fn )GetProcAddress( lib, #name ); \
	if ( !name && req ) { _snprintf_s( err, errLen, _TRUNCATE, "SDL2.dll is too old (missing %s). Use SDL 2.24 or newer.", #name ); return false; }
	PADHUB_SDL_FUNCS( PADHUB_SDL_GET )
#undef PADHUB_SDL_GET
	return true;
}
