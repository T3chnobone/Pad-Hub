#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include "log.h"

void Log( const char *fmt, ... )
{
	static wchar_t path[ MAX_PATH ] = {};
	if ( !path[ 0 ] )
	{
		GetModuleFileNameW( NULL, path, MAX_PATH );
		wchar_t *slash = wcsrchr( path, L'\\' );
		if ( slash ) slash[ 1 ] = 0;
		wcscat_s( path, L"pad-hub.log" );
		WIN32_FILE_ATTRIBUTE_DATA fa;
		if ( GetFileAttributesExW( path, GetFileExInfoStandard, &fa ) && fa.nFileSizeLow > 1024 * 1024 )
			DeleteFileW( path );
	}
	char msg[ 2048 ];
	va_list ap;
	va_start( ap, fmt );
	_vsnprintf_s( msg, sizeof( msg ), _TRUNCATE, fmt, ap );
	va_end( ap );
	SYSTEMTIME st;
	GetLocalTime( &st );
	FILE *f = _wfopen( path, L"ab" );
	if ( !f ) return;
	fprintf( f, "%04d-%02d-%02d %02d:%02d:%02d  %s\r\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, msg );
	fclose( f );
}
