// Pad Hub: a small background app that owns SDL2 game controllers and shares
// controller / lobby / score / menu info with games over localhost.
// The window shows each pad with its picture, lets you set PS4/PS5 light bar
// colours, and mirrors the Xbox 360 ring quadrant Windows lit for its XInput slot.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commdlg.h>
#include <wincodec.h>
#include <dwmapi.h>
#include <math.h>
#include <stdio.h>
#include <string>
#include <vector>
#include <unordered_map>
#include <algorithm>
#include "sdl_dyn.h"
#include "hub.h"
#include "log.h"
#include "library.h"
#include "update.h"
#include "catalog.h"

#pragma comment( lib, "windowscodecs.lib" )
#pragma comment( lib, "ole32.lib" )
#pragma comment( lib, "shell32.lib" )
#pragma comment( lib, "gdi32.lib" )
#pragma comment( lib, "user32.lib" )
#pragma comment( lib, "advapi32.lib" )
#pragma comment( lib, "dwmapi.lib" )
#pragma comment( lib, "comdlg32.lib" )

static const wchar_t *kMsgClass = L"PadHubTrayWindow";
static const UINT WM_TRAY = WM_APP + 1;
static const UINT WM_SHOWHUB = WM_APP + 2;
static const UINT WM_QUITHUB = WM_APP + 3;   // sent by `pad-hub.exe --quit`
enum { IDM_OPEN = 100, IDM_SETTINGS, IDM_STARTUP, IDM_KEEPLED, IDM_QUIT };

static Hub g_hub;
static SDL_Window *g_window = nullptr;
static SDL_Renderer *g_ren = nullptr;
static HWND g_msgWnd = nullptr;
static HICON g_trayIcon = nullptr;
static bool g_running = true;
static bool g_wantSettings = false;
static Uint32 g_lastSettingsDraw = 0;   // tray menu: open the Settings window
static bool g_wantShow = false;
static UINT g_taskbarCreated = 0;
static IWICImagingFactory *g_wic = nullptr;

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------
static std::wstring Widen( const std::string &s )
{
	if ( s.empty() ) return L"";
	int n = MultiByteToWideChar( CP_UTF8, 0, s.c_str(), ( int )s.size(), nullptr, 0 );
	std::wstring w( n, 0 );
	MultiByteToWideChar( CP_UTF8, 0, s.c_str(), ( int )s.size(), &w[ 0 ], n );
	return w;
}

static std::string Narrow( const std::wstring &w )
{
	if ( w.empty() ) return "";
	int n = WideCharToMultiByte( CP_UTF8, 0, w.c_str(), ( int )w.size(), nullptr, 0, nullptr, nullptr );
	std::string s( n, 0 );
	WideCharToMultiByte( CP_UTF8, 0, w.c_str(), ( int )w.size(), &s[ 0 ], n, nullptr, nullptr );
	return s;
}

static std::string ClipboardText()
{
	std::string out;
	if ( !OpenClipboard( nullptr ) ) return out;
	if ( HANDLE h = GetClipboardData( CF_UNICODETEXT ) )
		if ( const wchar_t *w = ( const wchar_t * )GlobalLock( h ) ) { out = Narrow( w ); GlobalUnlock( h ); }
	CloseClipboard();
	return out;
}

static std::wstring ExeDir()
{
	wchar_t path[ MAX_PATH ];
	GetModuleFileNameW( NULL, path, MAX_PATH );
	wchar_t *slash = wcsrchr( path, L'\\' );
	if ( slash ) slash[ 1 ] = 0;
	return path;
}

// ---------------------------------------------------------------------------
// Images (WIC)
// ---------------------------------------------------------------------------
struct Image { std::vector<uint32_t> px; int w = 0, h = 0; };

static bool LoadImageFile( const std::wstring &path, int tw, int th, Image &out )
{
	if ( !g_wic ) return false;
	IWICBitmapDecoder *dec = nullptr;
	IWICBitmapFrameDecode *frame = nullptr;
	IWICBitmapScaler *scaler = nullptr;
	IWICFormatConverter *conv = nullptr;
	bool ok = false;
	if ( SUCCEEDED( g_wic->CreateDecoderFromFilename( path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec ) ) &&
		SUCCEEDED( dec->GetFrame( 0, &frame ) ) )
	{
		IWICBitmapSource *src = frame;
		UINT w, h;
		frame->GetSize( &w, &h );
		if ( tw > 0 && th > 0 && SUCCEEDED( g_wic->CreateBitmapScaler( &scaler ) ) &&
			SUCCEEDED( scaler->Initialize( frame, tw, th, WICBitmapInterpolationModeFant ) ) )
		{
			src = scaler; w = tw; h = th;
		}
		if ( SUCCEEDED( g_wic->CreateFormatConverter( &conv ) ) &&
			SUCCEEDED( conv->Initialize( src, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom ) ) )
		{
			out.w = w; out.h = h;
			out.px.resize( ( size_t )w * h );
			ok = SUCCEEDED( conv->CopyPixels( nullptr, w * 4, w * h * 4, ( BYTE * )out.px.data() ) );
		}
	}
	if ( conv ) conv->Release();
	if ( scaler ) scaler->Release();
	if ( frame ) frame->Release();
	if ( dec ) dec->Release();
	return ok;
}

static bool SavePng( const std::wstring &path, const uint32_t *px, int w, int h )
{
	IWICStream *stream = nullptr;
	IWICBitmapEncoder *enc = nullptr;
	IWICBitmapFrameEncode *frame = nullptr;
	bool ok = false;
	if ( SUCCEEDED( g_wic->CreateStream( &stream ) ) && SUCCEEDED( stream->InitializeFromFilename( path.c_str(), GENERIC_WRITE ) ) &&
		SUCCEEDED( g_wic->CreateEncoder( GUID_ContainerFormatPng, nullptr, &enc ) ) && SUCCEEDED( enc->Initialize( stream, WICBitmapEncoderNoCache ) ) &&
		SUCCEEDED( enc->CreateNewFrame( &frame, nullptr ) ) && SUCCEEDED( frame->Initialize( nullptr ) ) )
	{
		WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
		frame->SetSize( w, h );
		frame->SetPixelFormat( &fmt );
		ok = SUCCEEDED( frame->WritePixels( h, w * 4, w * h * 4, ( BYTE * )px ) ) && SUCCEEDED( frame->Commit() ) && SUCCEEDED( enc->Commit() );
	}
	if ( frame ) frame->Release();
	if ( enc ) enc->Release();
	if ( stream ) stream->Release();
	return ok;
}

static SDL_Texture *MakeTexture( const uint32_t *px, int w, int h )
{
	SDL_Texture *t = SDL_CreateTexture( g_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h );
	if ( !t ) return nullptr;
	SDL_UpdateTexture( t, nullptr, px, w * 4 );
	SDL_SetTextureBlendMode( t, SDL_BLENDMODE_BLEND );
	return t;
}

// ---------------------------------------------------------------------------
// Text (GDI renders, SDL draws)
// ---------------------------------------------------------------------------
// Everything is laid out in 96-DPI units and drawn at g_drawScale (monitor DPI x anchor fit).
// Text and pictures are rasterised at the final pixel size so they stay sharp.
static float g_drawScale = 1.0f;

struct TextTex { SDL_Texture *tex = nullptr; int w = 0, h = 0; Uint32 used = 0; };
static std::unordered_map<std::string, TextTex> g_text;

static TextTex &Text( const std::string &s, int px, bool bold )
{
	std::string key = std::to_string( px ) + ( bold ? "b|" : "r|" ) + s;
	auto it = g_text.find( key );
	if ( it != g_text.end() ) { it->second.used = SDL_GetTicks(); return it->second; }

	if ( g_text.size() > 600 )
	{
		for ( auto &kv : g_text ) SDL_DestroyTexture( kv.second.tex );
		g_text.clear();
	}

	TextTex tt;
	std::wstring w = Widen( s );
	HDC dc = CreateCompatibleDC( nullptr );
	HFONT font = CreateFontW( -px, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS,
		CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI" );
	HGDIOBJ old = SelectObject( dc, font );
	SIZE sz = { 1, px };
	if ( !w.empty() ) GetTextExtentPoint32W( dc, w.c_str(), ( int )w.size(), &sz );
	tt.w = std::max<int>( 1, sz.cx + 2 );
	tt.h = std::max<int>( 1, sz.cy );
	BITMAPINFO bi = {};
	bi.bmiHeader.biSize = sizeof( bi.bmiHeader );
	bi.bmiHeader.biWidth = tt.w;
	bi.bmiHeader.biHeight = -tt.h;
	bi.bmiHeader.biPlanes = 1;
	bi.bmiHeader.biBitCount = 32;
	void *bits = nullptr;
	HBITMAP bmp = CreateDIBSection( dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0 );
	if ( bmp && bits )
	{
		HGDIOBJ oldBmp = SelectObject( dc, bmp );
		memset( bits, 0, ( size_t )tt.w * tt.h * 4 );
		SetBkMode( dc, TRANSPARENT );
		SetTextColor( dc, RGB( 255, 255, 255 ) );
		TextOutW( dc, 1, 0, w.c_str(), ( int )w.size() );
		GdiFlush();
		uint32_t *p = ( uint32_t * )bits;
		for ( int i = 0; i < tt.w * tt.h; ++i )
		{
			uint32_t c = p[ i ];
			uint32_t a = std::max( std::max( ( c >> 16 ) & 0xFF, ( c >> 8 ) & 0xFF ), c & 0xFF );
			p[ i ] = ( a << 24 ) | 0xFFFFFF;
		}
		tt.tex = MakeTexture( p, tt.w, tt.h );
		SelectObject( dc, oldBmp );
		DeleteObject( bmp );
	}
	SelectObject( dc, old );
	DeleteObject( font );
	DeleteDC( dc );
	tt.used = SDL_GetTicks();
	return g_text[ key ] = tt;
}

static int RasterPx( int px ) { return std::max( 1, ( int )lroundf( px * g_drawScale ) ); }

// Draws text; returns its width. align: 0 left, 1 centre, 2 right (relative to x). maxW clips.
static int UIText( const std::string &s, int x, int y, int px, bool bold, SDL_Color c, int align = 0, int maxW = 0 )
{
	if ( s.empty() ) return 0;
	TextTex &t = Text( s, RasterPx( px ), bold );
	if ( !t.tex ) return 0;
	float k = g_drawScale;
	int srcW = t.w;
	if ( maxW > 0 && srcW > ( int )( maxW * k ) ) srcW = std::max( 1, ( int )( maxW * k ) );
	int w = ( int )ceilf( srcW / k );
	if ( align == 1 ) x -= w / 2;
	else if ( align == 2 ) x -= w;
	SDL_SetTextureColorMod( t.tex, c.r, c.g, c.b );
	SDL_SetTextureAlphaMod( t.tex, c.a );
	// one texture pixel per screen pixel, on whole pixels, so nothing is resampled
	SDL_Rect src = { 0, 0, srcW, t.h };
	SDL_FRect dst = { roundf( x * k ) / k, roundf( y * k ) / k, srcW / k, t.h / k };
	SDL_RenderCopyF( g_ren, t.tex, &src, &dst );
	return w;
}

static int TextWidth( const std::string &s, int px, bool bold ) { return s.empty() ? 0 : ( int )ceilf( Text( s, RasterPx( px ), bold ).w / g_drawScale ); }

// ---------------------------------------------------------------------------
// Shapes
// ---------------------------------------------------------------------------
static void Fill( int x, int y, int w, int h, SDL_Color c )
{
	SDL_SetRenderDrawColor( g_ren, c.r, c.g, c.b, c.a );
	SDL_Rect r = { x, y, w, h };
	SDL_RenderFillRect( g_ren, &r );
}

static void FillArc( float cx, float cy, float r0, float r1, float a0, float a1, SDL_Color c, SDL_Color cOuter )
{
	const int seg = 32;
	SDL_Vertex v[ ( seg + 1 ) * 2 ];
	int idx[ seg * 6 ];
	for ( int i = 0; i <= seg; ++i )
	{
		float a = ( a0 + ( a1 - a0 ) * i / seg ) * 3.14159265f / 180.0f;
		float ca = cosf( a ), sa = sinf( a );
		v[ i * 2 ] = { { cx + ca * r0, cy + sa * r0 }, c, { 0, 0 } };
		v[ i * 2 + 1 ] = { { cx + ca * r1, cy + sa * r1 }, cOuter, { 0, 0 } };
	}
	for ( int i = 0; i < seg; ++i )
	{
		int b = i * 2;
		int *q = idx + i * 6;
		q[ 0 ] = b; q[ 1 ] = b + 1; q[ 2 ] = b + 2;
		q[ 3 ] = b + 1; q[ 4 ] = b + 3; q[ 5 ] = b + 2;
	}
	SDL_RenderGeometry( g_ren, nullptr, v, ( seg + 1 ) * 2, idx, seg * 6 );
}

static void FillRound( int x, int y, int w, int h, int r, SDL_Color c )
{
	r = std::min( r, std::min( w, h ) / 2 );
	Fill( x + r, y, w - 2 * r, h, c );
	Fill( x, y + r, r, h - 2 * r, c );
	Fill( x + w - r, y + r, r, h - 2 * r, c );
	FillArc( ( float )( x + r ), ( float )( y + r ), 0, ( float )r, 180, 270, c, c );
	FillArc( ( float )( x + w - r ), ( float )( y + r ), 0, ( float )r, 270, 360, c, c );
	FillArc( ( float )( x + r ), ( float )( y + h - r ), 0, ( float )r, 90, 180, c, c );
	FillArc( ( float )( x + w - r ), ( float )( y + h - r ), 0, ( float )r, 0, 90, c, c );
}

static void FillQuad( const SDL_FPoint p[ 4 ], SDL_Color c )
{
	SDL_Vertex v[ 4 ];
	for ( int i = 0; i < 4; ++i ) v[ i ] = { p[ i ], c, { 0, 0 } };
	int idx[ 6 ] = { 0, 1, 2, 0, 2, 3 };
	SDL_RenderGeometry( g_ren, nullptr, v, 4, idx, 6 );
}

static SDL_Color Rgba( int r, int g, int b, int a = 255 ) { return { ( Uint8 )r, ( Uint8 )g, ( Uint8 )b, ( Uint8 )a }; }

// ---------------------------------------------------------------------------
// UI
// ---------------------------------------------------------------------------
static const SDL_Color kBg = Rgba( 18, 20, 26 );
static const SDL_Color kCard = Rgba( 30, 33, 42 );
static const SDL_Color kCardHi = Rgba( 38, 42, 54 );
static const SDL_Color kText = Rgba( 236, 238, 244 );
static const SDL_Color kMuted = Rgba( 150, 156, 172 );
static const SDL_Color kAccent = Rgba( 92, 200, 120 );
static const SDL_Color kWarn = Rgba( 240, 120, 100 );

// Interface size (Settings > Interface): Minimal shows small pad cards only; Pads adds
// player details and the Players page; Full adds the Games page (launcher).
enum UiMode { UI_MINIMAL, UI_PADS, UI_FULL };
static int g_uiMode = UI_PADS;
// small cards: Minimal, and the pads strip in Full (the library gets the space)
static bool CompactCards() { return g_uiMode != UI_PADS; }
// card and header sizes for the current interface size (set by ApplyUiMode)
static int kCardW = 260;
static int kCardH = 328;
static int kImgW = 236;
static int kImgH = 177;
static int kHeaderH = 64;
static const int kGap = 16;      // between cards and round the edges

enum PicKind { PIC_X360, PIC_PS4, PIC_PS5, PIC_XONE, PIC_COUNT };
static SDL_Texture *g_pics[ PIC_COUNT ] = {};

// Colour names for the light bar line on each card
struct Swatch { const char *name; int r, g, b; };
static const Swatch kSwatches[] = {
	{ "Red", 255, 0, 0 }, { "Orange", 255, 100, 0 }, { "Yellow", 255, 210, 0 }, { "Green", 0, 255, 40 },
	{ "Cyan", 0, 220, 255 }, { "Blue", 0, 50, 255 }, { "Purple", 140, 0, 255 }, { "Pink", 255, 0, 140 }, { "White", 255, 255, 255 },
};

enum HitKind { HIT_RUMBLE, HIT_TAB, HIT_PADD, HIT_PNAME, HIT_PDEL, HIT_PLINK, HIT_ANCHOR, HIT_TOGGLE, HIT_UIMODE, HIT_GADD, HIT_GLAUNCH, HIT_GDEL, HIT_PICKNAME, HIT_PICKSTEAM, HIT_PICKBACK, HIT_PICKCANCEL, HIT_FULLSCREEN, HIT_KEY, HIT_GMENU, HIT_COVERPICK, HIT_COVERMORE, HIT_COVERCLOSE, HIT_SGDB, HIT_PSCROLL, HIT_UPDATE, HIT_ADDMENU, HIT_GHGAME, HIT_GHCLOSE, HIT_DISPLAY, HIT_SETAPPLY, HIT_SETCLOSE, HIT_SETSCROLL };
struct Hit { SDL_Rect r; HitKind kind; std::string pad; int arg; int arg2 = 0; };
static int g_tab = 0;              // 0 controllers (Home), 1 players, 2 settings
static int g_editPerson = -1;      // person whose name is being typed
static std::string g_editText;
static std::vector<Hit> g_hits;
struct SettingsWin
{
	SDL_Window *win = nullptr;
	SDL_Renderer *ren = nullptr;
	HWND hwnd = nullptr;
	std::unordered_map<std::string, TextTex> text;
	std::vector<Hit> hits;
	int mouseX = -1, mouseY = -1, scroll = 0, contentH = 0, headerH = 0;
	float drawScale = 1;
	bool in = false;
};
static SettingsWin g_set;
static int g_scroll = 0;
static int g_contentH = 0;
static int g_mouseX = -1, g_mouseY = -1;

// Window anchoring (Settings page). Anchored to the top or bottom the pads sit in
// one row; to the left or right, in one column; in a corner, whichever fits bigger.
enum Layout { LAYOUT_GRID, LAYOUT_ROW, LAYOUT_COLUMN };
static int g_layout = LAYOUT_GRID;
static float g_uiScale = 1.0f;       // the whole window is drawn smaller when a row/column would not fit
static float g_picScale = 0;         // g_drawScale the pad pictures were last loaded at
static int kMinW = 420;         // room for the title and the tabs (smaller in Minimal)
static const float kMinScale = 0.6f; // below this text gets unreadable; scroll instead
struct AnchorDef { const char *key, *label; int col, row; };
static const AnchorDef kAnchors[ 9 ] = {
	{ "top-left", "Top left", 0, 0 }, { "top", "Top", 1, 0 }, { "top-right", "Top right", 2, 0 },
	{ "left", "Left", 0, 1 }, { "none", "Free", 1, 1 }, { "right", "Right", 2, 1 },
	{ "bottom-left", "Bottom left", 0, 2 }, { "bottom", "Bottom", 1, 2 }, { "bottom-right", "Bottom right", 2, 2 },
};
static const int kAnchorNone = 4;
static void ApplyAnchor( bool startup = false );
static bool g_fullscreen = false;   // big-screen mode: borderless, covers the taskbar
static void ToggleFullscreen();
static float DpiScale();
static HWND HubHwnd();
static HWND g_dpiHwnd = nullptr;   // while drawing the Settings window: its monitor's scaling
static void LoadPics( float scale );
static bool StartupEnabled();
static void SetStartup( bool on );

static Pad *FindPad( const std::string &id )
{
	for ( auto &p : g_hub.pads ) if ( p.id == id ) return &p;
	return nullptr;
}

static bool Inside( const SDL_Rect &r, int x, int y ) { return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; }
static bool Hover( const SDL_Rect &r ) { return Inside( r, g_mouseX, g_mouseY ); }

static PicKind PicFor( int type )
{
	if ( type == PADTYPE_PS5 ) return PIC_PS5;
	if ( type == PADTYPE_PS4 || type == PADTYPE_PS3 ) return PIC_PS4;
	if ( type == PADTYPE_XBOXONE ) return g_pics[ PIC_XONE ] ? PIC_XONE : PIC_X360;
	return PIC_X360;
}

// Lit quadrant of the Xbox 360 ring of light: slot 1 top-left, 2 top-right, 3 bottom-left, 4 bottom-right.
static void DrawRing( float cx, float cy, float r0, float r1, int slot, SDL_Color unlit )
{
	static const float starts[ 4 ] = { 180, 270, 90, 0 }; // screen angles, y down
	float g = ( r1 - r0 ) * 0.9f;
	for ( int q = 0; q < 4; ++q )
	{
		float a0 = starts[ q ] + 7, a1 = starts[ q ] + 83;
		if ( q == slot )
		{
			FillArc( cx, cy, r1, r1 + g, a0 - 4, a1 + 4, Rgba( 120, 255, 120, 110 ), Rgba( 120, 255, 120, 0 ) );
			FillArc( cx, cy, r0 - g * 0.7f, r0, a0 - 4, a1 + 4, Rgba( 120, 255, 120, 0 ), Rgba( 120, 255, 120, 110 ) );
			FillArc( cx, cy, r0, r1, a0, a1, Rgba( 150, 255, 140 ), Rgba( 90, 230, 90 ) );
		}
		else
			FillArc( cx, cy, r0, r1, a0, a1, unlit, unlit );
	}
}

static void DrawXboxRing( int ix, int iy, float sx, float sy, int slot )
{
	DrawRing( ix + 573 * sx, iy + 277 * sy, 50 * sx, 61 * sx, slot, Rgba( 70, 74, 80, 200 ) );
}

// The colour the light bar shows: the one a game asked the hub for, else SDL's
// default for the pad's player number (SDL's PS4/PS5 table, at full brightness).
static void ShownLed( const Pad &p, Uint8 out[ 3 ], bool *isDefault )
{
	*isDefault = !p.ledSet;
	if ( p.ledSet ) { out[ 0 ] = p.led[ 0 ]; out[ 1 ] = p.led[ 1 ]; out[ 2 ] = p.led[ 2 ]; return; }
	static const Uint8 def[ 7 ][ 3 ] = { { 0, 0, 255 }, { 255, 0, 0 }, { 0, 255, 0 }, { 255, 0, 255 }, { 255, 128, 0 }, { 0, 255, 255 }, { 255, 255, 255 } };
	int i = p.playerIndex >= 0 ? p.playerIndex % 7 : 0;
	out[ 0 ] = def[ i ][ 0 ]; out[ 1 ] = def[ i ][ 1 ]; out[ 2 ] = def[ i ][ 2 ];
}

static std::string LedName( const Uint8 c[ 3 ] )
{
	if ( c[ 0 ] < 12 && c[ 1 ] < 12 && c[ 2 ] < 12 ) return "Off";
	// compare hue/brightness-normalised colours so dim and bright versions get the same name
	float m = ( float )std::max( { c[ 0 ], c[ 1 ], c[ 2 ] } );
	float r = c[ 0 ] / m, g = c[ 1 ] / m, b = c[ 2 ] / m;
	const char *best = "Custom";
	float bestD = 1e9f;
	for ( const Swatch &s : kSwatches )
	{
		float sm = ( float )std::max( { s.r, s.g, s.b } );
		float dr = r - s.r / sm, dg = g - s.g / sm, db = b - s.b / sm;
		float d = dr * dr + dg * dg + db * db;
		if ( d < bestD ) { bestD = d; best = s.name; }
	}
	return best;
}

static void DrawLightBar( const Pad &p, int ix, int iy, float sx, float sy )
{
	Uint8 led[ 3 ];
	bool dflt;
	ShownLed( p, led, &dflt );
	SDL_Color c = Rgba( led[ 0 ], led[ 1 ], led[ 2 ] );
	SDL_Color glow = Rgba( led[ 0 ], led[ 1 ], led[ 2 ], 90 );
	auto P = [ & ]( float x, float y ) { return SDL_FPoint{ ix + x * sx, iy + y * sy }; };
	if ( p.type == PADTYPE_PS5 )
	{
		// light strips down both sides of the touchpad
		SDL_FPoint l[ 4 ] = { P( 362, 140 ), P( 374, 140 ), P( 396, 312 ), P( 384, 312 ) };
		SDL_FPoint r[ 4 ] = { P( 778, 140 ), P( 790, 140 ), P( 768, 312 ), P( 756, 312 ) };
		SDL_FPoint lg[ 4 ] = { P( 352, 132 ), P( 384, 132 ), P( 406, 320 ), P( 374, 320 ) };
		SDL_FPoint rg[ 4 ] = { P( 768, 132 ), P( 800, 132 ), P( 778, 320 ), P( 746, 320 ) };
		FillQuad( lg, glow );
		FillQuad( rg, glow );
		FillQuad( l, c );
		FillQuad( r, c );
	}
	else
	{
		// PS4: light strip in the slot at the top of the touchpad
		int x0 = ( int )( ix + 456 * sx ), y0 = ( int )( iy + 151 * sy ), w = ( int )( 238 * sx ), h = std::max( 3, ( int )( 16 * sy ) );
		FillRound( x0 - 4, y0 - 4, w + 8, h + 8, h, glow );
		FillRound( x0, y0, w, h, h / 2, c );
	}
}

// One line under a card: the light bar colour, the 360 ring quadrant, or why there's no light
static void DrawLightLine( const Pad &p, int lx, int ty, int w, int px )
{
	int chip = px + 3, off = chip + 8;
	if ( p.hasLed || p.type == PADTYPE_PS4 || p.type == PADTYPE_PS5 )
	{
		Uint8 led[ 3 ];
		bool dflt;
		ShownLed( p, led, &dflt );
		FillRound( lx, ty + 1, chip, chip, 4, Rgba( 90, 96, 112 ) );
		FillRound( lx + 2, ty + 3, chip - 4, chip - 4, 3, Rgba( led[ 0 ], led[ 1 ], led[ 2 ] ) );
		int lw = UIText( "Light bar: " + LedName( led ), lx + off, ty, px, true, kText, 0, w - off );
		UIText( dflt ? "player default" : "set by game", lx + off + lw + 6, ty + 1, px - 1, false, kMuted, 0, w - off - 6 - lw );
	}
	else if ( p.type == PADTYPE_XBOX360 )
	{
		static const char *quad[ 4 ] = { "top left", "top right", "bottom left", "bottom right" };
		int slot = p.xinputSlot;
		DrawRing( ( float )( lx + chip / 2 ), ( float )( ty + chip / 2 + 1 ), chip * 0.3f, chip * 0.55f, slot, Rgba( 70, 74, 88 ) );
		if ( slot >= 0 && slot < 4 )
			UIText( "Ring: quadrant " + std::to_string( slot + 1 ) + " (" + quad[ slot ] + ")", lx + off, ty, px, true, kText, 0, w - off );
		else
			UIText( "Press a button to read its ring", lx + off, ty, px, false, kMuted, 0, w - off );
	}
	else if ( p.type == PADTYPE_XBOXONE )
		UIText( "No player light; badge shows its slot", lx, ty, px - 1, false, kMuted, 0, w );
	else
		UIText( "No light the hub can show", lx, ty, px - 1, false, kMuted, 0, w );
}

static void DrawCard( Pad &p, int x, int y, Uint32 now )
{
	bool flash = p.lastPress && now - p.lastPress < 250;
	bool menu = g_hub.IsMenuPad( p );
	FillRound( x - 2, y - 2, kCardW + 4, kCardH + 4, 12, flash ? kAccent : ( menu ? Rgba( 230, 190, 70 ) : kBg ) );
	FillRound( x, y, kCardW, kCardH, 10, kCard );

	// picture
	int ix = x + ( kCardW - kImgW ) / 2, iy = y + ( CompactCards() ? 8 : 10 );
	SDL_Texture *pic = g_pics[ PicFor( p.type ) ];
	if ( pic )
	{
		SDL_Rect dst = { ix, iy, kImgW, kImgH };
		bool other = p.type != PADTYPE_XBOX360 && p.type != PADTYPE_XBOXONE && p.type != PADTYPE_PS4 && p.type != PADTYPE_PS5;
		SDL_SetTextureAlphaMod( pic, other ? 110 : 255 );
		SDL_RenderCopy( g_ren, pic, nullptr, &dst );
		SDL_SetTextureAlphaMod( pic, 255 );
	}
	float sx = kImgW / 1152.0f, sy = kImgH / 864.0f;
	if ( p.type == PADTYPE_XBOX360 ) DrawXboxRing( ix, iy, sx, sy, p.xinputSlot );
	if ( p.type == PADTYPE_PS4 || p.type == PADTYPE_PS5 ) DrawLightBar( p, ix, iy, sx, sy );

	// heading
	int pad = CompactCards() ? 10 : 12, w = kCardW - 2 * pad;
	int ty = iy + kImgH + 4;
	const HubClient *who = nullptr;
	const Json *lobby = g_hub.LobbyFor( p, &who );
	std::string badge;
	if ( lobby && lobby->has( "player" ) ) badge = "Player " + lobby->str( "player" );
	else if ( p.xinputSlot >= 0 && p.xinputSlot < 4 )
		badge = "XInput " + std::to_string( p.xinputSlot + 1 );
	int badgeW = 0;
	if ( !badge.empty() )
	{
		int bpx = CompactCards() ? 11 : 12;
		badgeW = TextWidth( badge, bpx, true ) + 14;
		FillRound( x + kCardW - pad - badgeW, ty + 1, badgeW, bpx + 8, ( bpx + 8 ) / 2, lobby ? kAccent : Rgba( 70, 76, 92 ) );
		UIText( badge, x + kCardW - pad - badgeW / 2, ty + 4, bpx, true, lobby ? Rgba( 10, 30, 14 ) : kText, 1 );
	}
	UIText( p.type == PADTYPE_XBOXONE ? "Xbox One / Series" : Hub::TypeName( p.type ), x + pad, ty, CompactCards() ? 13 : 16, true, kText, 0, w - badgeW - 6 );
	if ( CompactCards() )
	{
		DrawLightLine( p, x + pad, ty + 22, w, 11 );
		return;
	}
	ty += 24;
	std::string sub = p.name;
	if ( p.power >= 0 && p.power <= 4 ) sub += std::string( "  \xC2\xB7  " ) + ( p.power == 4 ? "wired" : std::string( "battery " ) + Hub::PowerName( p.power ) );
	UIText( sub, x + pad, ty, 12, false, kMuted, 0, w );
	ty += 18;

	// lobby / profile / team
	std::string info;
	if ( lobby )
	{
		std::string profile = lobby->str( "profile" ), team = lobby->str( "team" );
		info = profile.empty() ? "In the lobby" : profile;
		int person = who ? g_hub.PersonFor( who->app, profile ) : -1;
		if ( person >= 0 && g_hub.people[ person ].name != profile ) info += " (" + g_hub.people[ person ].name + ")";
		if ( !team.empty() ) info += "  \xC2\xB7  Team " + team;
		if ( who && !who->app.empty() ) info += "  \xC2\xB7  " + who->app;
	}
	else info = "Not in a game lobby";
	UIText( info, x + pad, ty, 13, lobby != nullptr, lobby ? kText : kMuted, 0, w );
	ty += 18;
	if ( menu ) UIText( "Controls the menus", x + pad, ty, 12, true, Rgba( 240, 200, 90 ) );
	ty += 20;

	// light
	DrawLightLine( p, x + pad, ty, w, 13 );

	// rumble / identify
	SDL_Rect rb = { x + pad, y + kCardH - 32, 72, 22 };
	FillRound( rb.x, rb.y, rb.w, rb.h, 11, Hover( rb ) ? kCardHi : Rgba( 44, 48, 60 ) );
	UIText( "Rumble", rb.x + rb.w / 2, rb.y + 3, 12, true, kText, 1 );
	g_hits.push_back( { rb, HIT_RUMBLE, p.id, 0 } );
	UIText( "Press a button to find it", x + kCardW - pad, y + kCardH - 28, 11, false, kMuted, 2 );
}

static void DrawHeader( int winW )
{
	Fill( 0, 0, winW, kHeaderH, Rgba( 24, 27, 35 ) );
	UIText( "Pad Hub", 16, 8, 22, true, kText );
	// tabs shown depend on the interface size; ids: 0 controllers (Home in Full), 1 players, 2 settings
	const char *names[ 3 ] = { g_uiMode == UI_FULL ? "Home" : "Controllers", "Players", "Settings" };
	std::vector<int> tabs = { 0 };
	if ( g_uiMode != UI_MINIMAL ) tabs.push_back( 1 );
	tabs.push_back( 2 );
	int tx = 16 + TextWidth( "Pad Hub", 22, true ) + 16;
	for ( int t : tabs )
	{
		int w = TextWidth( names[ t ], 13, true ) + 22;
		SDL_Rect r = { tx, 9, w, 26 };
		bool sel = t == 2 ? g_set.win != nullptr : g_tab == t;
		FillRound( r.x, r.y, r.w, r.h, 13, sel ? Rgba( 60, 66, 84 ) : ( Hover( r ) ? Rgba( 40, 44, 56 ) : Rgba( 30, 33, 42 ) ) );
		UIText( names[ t ], r.x + w / 2, r.y + 5, 13, true, sel ? kText : kMuted, 1 );
		g_hits.push_back( { r, HIT_TAB, "", t } );
		tx += w + 6;
	}
	// full-screen button, top right: four corner brackets (pointing in once full screen)
	{
		SDL_Rect fb = { winW - 16 - 34, 9, 34, 26 };
		FillRound( fb.x, fb.y, fb.w, fb.h, 8, Hover( fb ) ? Rgba( 60, 66, 84 ) : Rgba( 36, 40, 52 ) );
		SDL_Color c = Hover( fb ) ? kText : Rgba( 200, 205, 218 );
		int bx = fb.x + 9, by = fb.y + 6, bw = 16, bh = 14, t = 2, l = 5;
		for ( int corner = 0; corner < 4; ++corner )
		{
			int sxn = ( corner & 1 ) ? -1 : 1, syn = ( corner & 2 ) ? -1 : 1;   // direction towards the centre
			int px = ( corner & 1 ) ? bx + bw - t : bx, py = ( corner & 2 ) ? by + bh - t : by;   // corner square
			if ( g_fullscreen ) { px += sxn * ( l - t ); py += syn * ( l - t ); sxn = -sxn; syn = -syn; }   // corner moved in, arms point out
			Fill( sxn > 0 ? px : px - l + t, py, l, t, c );   // horizontal arm
			Fill( px, syn > 0 ? py : py - l + t, t, l, c );   // vertical arm
		}
		g_hits.push_back( { fb, HIT_FULLSCREEN, "", 0 } );
	}
	if ( g_uiMode == UI_MINIMAL ) return;   // just the tabs
	std::string sub;
	SDL_Color subc = kMuted;
	if ( !g_hub.listening ) { sub = g_hub.listenError; subc = kWarn; }
	else
	{
		std::vector<std::string> apps = g_hub.AppNames();
		sub = "Games connect on port " + std::to_string( g_hub.port ) + "  \xC2\xB7  ";
		if ( apps.empty() ) sub += "No games connected";
		else
		{
			sub += "Connected: ";
			for ( size_t i = 0; i < apps.size(); ++i ) sub += ( i ? ", " : "" ) + apps[ i ];
		}
	}
	int subMax = winW < 700 ? winW - 34 : winW / 2;   // a narrow (side-anchored) window has no scores beside it
	UIText( sub, 17, 41, 12, false, subc, 0, subMax );

	// right side: menu owner and team scores, left out when a narrow window has no room
	int leftLimit = std::max( tx, 17 + std::min( TextWidth( sub, 12, false ), subMax ) ) + 12;
	int rx = winW - 16 - 34 - 10;   // left of the full-screen button
	const Json &sc = g_hub.Scores();
	const Json *teams = sc.get( "teams" );
	Json topPlayers;
	if ( ( !teams || teams->a.empty() ) && sc.get( "players" ) )
	{
		// No teams: show the top four players instead
		std::vector<Json> ps = sc.get( "players" )->a;
		std::stable_sort( ps.begin(), ps.end(), []( const Json &a, const Json &b ) { return a.num( "score" ) > b.num( "score" ); } );
		topPlayers = Json::array();
		for ( size_t i = 0; i < ps.size() && i < 4; ++i ) topPlayers.push( ps[ i ] );
		teams = &topPlayers;
	}
	if ( teams )
	{
		for ( int i = ( int )teams->a.size() - 1; i >= 0; --i )
		{
			const Json &t = teams->a[ i ];
			std::string name = t.str( "name", "Team" ), score = t.str( "score", "0" );
			int w = std::max( TextWidth( name, 11, false ), TextWidth( score, 20, true ) ) + 22;
			if ( rx - w < leftLimit ) break;
			rx -= w;
			SDL_Color tc = kCardHi;
			if ( const Json *col = t.get( "color" ) )
				if ( col->isArr() && col->a.size() >= 3 ) tc = Rgba( ( int )col->a[ 0 ].n, ( int )col->a[ 1 ].n, ( int )col->a[ 2 ].n, 90 );
			FillRound( rx, 8, w, 48, 8, tc );
			UIText( name, rx + w / 2, 11, 11, false, kMuted, 1 );
			UIText( score, rx + w / 2, 26, 20, true, kText, 1 );
			rx -= 8;
		}
	}
	std::string menu = g_hub.MenuLabel();
	if ( !menu.empty() )
	{
		std::string label = "Menu: " + menu;
		int w = TextWidth( label, 13, true ) + 22;
		if ( rx - w < leftLimit ) return;
		rx -= w;
		FillRound( rx, 19, w, 26, 13, Rgba( 70, 60, 24 ) );
		UIText( label, rx + w / 2, 24, 13, true, Rgba( 245, 205, 95 ), 1 );
	}
}

// Profile names each game knows, in a stable order (the People page's columns)
static std::vector<std::string> PeopleApps()
{
	std::vector<std::string> apps;
	for ( auto &kv : g_hub.knownProfiles ) apps.push_back( kv.first );
	for ( auto &p : g_hub.people )
		for ( auto &kv : p.profiles )
			if ( std::find( apps.begin(), apps.end(), kv.first ) == apps.end() ) apps.push_back( kv.first );
	std::sort( apps.begin(), apps.end(), []( const std::string &a, const std::string &b ) { return _stricmp( a.c_str(), b.c_str() ) < 0; } );
	return apps;
}

static SDL_Rect Intersect( const SDL_Rect &a, const SDL_Rect &b )
{
	int x0 = std::max( a.x, b.x ), y0 = std::max( a.y, b.y ), x1 = std::min( a.x + a.w, b.x + b.w ), y1 = std::min( a.y + a.h, b.y + b.h );
	return { x0, y0, std::max( 0, x1 - x0 ), std::max( 0, y1 - y0 ) };
}

static int g_peopleScrollX = 0, g_peopleScrollMax = 0, g_peopleGamesX = 1 << 30;   // Players tab: the games row
static void DrawPeople( int winW, int winH )
{
	int viewH = winH - kHeaderH;
	SDL_Rect clip = { 0, kHeaderH, winW, viewH };
	SDL_RenderSetClipRect( g_ren, &clip );
	std::vector<std::string> apps = PeopleApps();
	const int gameW = 220, colW = 240, rowH = 48;
	int y = kHeaderH + 24 - g_scroll;
	int x = 32;
	UIText( "Link the profile each player uses in each game, so games with different names still know who's playing.", x, y, 15, false, kMuted, 0, winW - 64 );
	y += 34;
	SDL_Rect add = { x, y, 130, 32 };
	FillRound( add.x, add.y, add.w, add.h, 16, Hover( add ) ? Rgba( 70, 170, 100 ) : kAccent );
	UIText( "+ Add player", add.x + add.w / 2, add.y + 6, 15, true, Rgba( 10, 30, 14 ), 1 );
	g_hits.push_back( { add, HIT_PADD, "", 0 } );
	y += 52;

	// Players run across the top and games down the side. Game names stay put; the
	// players scroll sideways (mouse wheel over them, or the arrows by their names).
	int n = ( int )g_hub.people.size();
	int gx = x + gameW + 16 + 38, gw = std::max( colW, winW - 32 - gx - 38 );
	int totalW = n * ( colW + 12 ) - 12;
	g_peopleScrollMax = std::max( 0, totalW - gw );
	g_peopleScrollX = std::clamp( g_peopleScrollX, 0, g_peopleScrollMax );
	g_peopleGamesX = gx;
	auto inside = [ & ]( const SDL_Rect &r ) { return r.x >= gx - 1 && r.x + r.w <= gx + gw + 1; };
	SDL_Rect cols = Intersect( clip, { gx, kHeaderH, gw, viewH } );

	// heading row: "Game", then each player's name (click to rename) with a remove button
	UIText( "Game", x + 4, y + 10, 14, true, kMuted );
	if ( g_peopleScrollMax > 0 )
	{
		SDL_Rect l = { gx - 34, y + 6, 28, 26 }, r = { gx + gw + 6, y + 6, 28, 26 };
		bool canL = g_peopleScrollX > 0, canR = g_peopleScrollX < g_peopleScrollMax;
		FillRound( l.x, l.y, l.w, l.h, 13, canL ? ( Hover( l ) ? kCardHi : Rgba( 44, 48, 60 ) ) : kCard );
		FillRound( r.x, r.y, r.w, r.h, 13, canR ? ( Hover( r ) ? kCardHi : Rgba( 44, 48, 60 ) ) : kCard );
		UIText( "<", l.x + 14, l.y + 3, 16, true, canL ? kText : kMuted, 1 );
		UIText( ">", r.x + 14, r.y + 3, 16, true, canR ? kText : kMuted, 1 );
		g_hits.push_back( { l, HIT_PSCROLL, "", -1 } );
		g_hits.push_back( { r, HIT_PSCROLL, "", 1 } );
		int barY = y + rowH - 4, thumbW = std::max( 30, gw * gw / std::max( 1, totalW ) );
		Fill( gx, barY, gw, 3, Rgba( 40, 44, 56 ) );
		Fill( gx + ( gw - thumbW ) * g_peopleScrollX / std::max( 1, g_peopleScrollMax ), barY, thumbW, 3, kMuted );
	}
	SDL_RenderSetClipRect( g_ren, &cols );
	for ( int i = 0; i < n; ++i )
	{
		int cx = gx + i * ( colW + 12 ) - g_peopleScrollX;
		if ( cx + colW < gx || cx > gx + gw ) continue;
		const Person &p = g_hub.people[ i ];
		SDL_Rect nr = { cx, y, colW - 40, rowH - 10 };
		bool editing = g_editPerson == i;
		FillRound( nr.x, nr.y, nr.w, nr.h, 8, editing ? Rgba( 54, 60, 78 ) : ( Hover( nr ) ? kCardHi : kCard ) );
		if ( editing )
		{
			bool caret = ( SDL_GetTicks() / 500 ) % 2 == 0;
			int tw = UIText( g_editText, nr.x + 12, nr.y + 8, 16, true, kText, 0, nr.w - 24 );
			if ( caret ) Fill( nr.x + 14 + tw, nr.y + 9, 2, 20, kText );
		}
		else UIText( p.name, nr.x + 12, nr.y + 8, 16, true, kText, 0, nr.w - 20 );
		SDL_Rect del = { cx + colW - 34, y + 5, 28, 28 };
		FillRound( del.x, del.y, del.w, del.h, 14, Hover( del ) ? Rgba( 140, 55, 55 ) : Rgba( 44, 48, 60 ) );
		UIText( "x", del.x + 14, del.y + 4, 14, true, kText, 1 );
		if ( inside( nr ) ) g_hits.push_back( { nr, HIT_PNAME, "", i } );
		if ( inside( del ) ) g_hits.push_back( { del, HIT_PDEL, "", i } );
	}
	SDL_RenderSetClipRect( g_ren, &clip );
	y += rowH + 6;

	// one row per game
	for ( size_t j = 0; j < apps.size(); ++j )
	{
		FillRound( x, y, gameW, rowH - 10, 8, Rgba( 24, 27, 35 ) );
		UIText( apps[ j ], x + 12, y + 9, 15, true, kText, 0, gameW - 24 );
		SDL_RenderSetClipRect( g_ren, &cols );
		for ( int i = 0; i < n; ++i )
		{
			int cx = gx + i * ( colW + 12 ) - g_peopleScrollX;
			if ( cx + colW < gx || cx > gx + gw ) continue;
			const Person &p = g_hub.people[ i ];
			FillRound( cx, y, colW, rowH - 10, 8, kCard );
			auto it = p.profiles.find( apps[ j ] );
			bool linked = it != p.profiles.end();
			UIText( linked ? it->second : "not linked", cx + colW / 2, y + 9, 15, linked, linked ? kText : kMuted, 1, colW - 70 );
			SDL_Rect l = { cx, y, 32, rowH - 10 }, r = { cx + colW - 32, y, 32, rowH - 10 };
			UIText( "<", l.x + 16, l.y + 7, 18, true, Hover( l ) ? kText : kMuted, 1 );
			UIText( ">", r.x + 16, r.y + 7, 18, true, Hover( r ) ? kText : kMuted, 1 );
			if ( inside( l ) ) g_hits.push_back( { l, HIT_PLINK, apps[ j ], i, -1 } );
			if ( inside( r ) ) g_hits.push_back( { r, HIT_PLINK, apps[ j ], i, 1 } );
		}
		SDL_RenderSetClipRect( g_ren, &clip );
		y += rowH;
	}
	if ( apps.empty() )
	{
		UIText( "No game has shared its profiles yet. Start GoldenEye or Micro Machines once while the hub is open.", x, y + 6, 15, false, kMuted, 0, winW - 64 );
		y += 30;
	}
	if ( g_hub.people.empty() )
	{
		UIText( "Nobody yet. Add a player, then use < > to pick their profile in each game.", x, y + 6, 15, false, kMuted, 0, winW - 64 );
		y += 30;
	}
	g_contentH = y + g_scroll - kHeaderH + 40;
	g_scroll = std::clamp( g_scroll, 0, std::max( 0, g_contentH - viewH ) );
	g_hits.erase( std::remove_if( g_hits.begin(), g_hits.end(), []( const Hit &h ) { return h.r.y + h.r.h < kHeaderH; } ), g_hits.end() );
	SDL_RenderSetClipRect( g_ren, nullptr );
}

static void DrawToggle( int x, int y, int w, bool on, const std::string &label, int which )
{
	SDL_Rect r = { x, y, w, 30 };
	SDL_Rect sw = { x, y + 4, 42, 22 };
	FillRound( sw.x, sw.y, sw.w, sw.h, 11, on ? kAccent : ( Hover( r ) ? Rgba( 74, 80, 96 ) : Rgba( 58, 62, 76 ) ) );
	FillArc( ( float )( sw.x + ( on ? sw.w - 11 : 11 ) ), ( float )( sw.y + 11 ), 0, 8, 0, 360, kText, kText );
	UIText( label, x + 54, y + 5, 15, true, kText, 0, w - 54 );
	g_hits.push_back( { r, HIT_TOGGLE, "", which } );
}

// ---------------------------------------------------------------------------
// Displays: with 2 or 3 connected, Settings picks the one Pad Hub goes on (a choice is
// kept for each count, so it can differ between 2 and 3 displays).
// ---------------------------------------------------------------------------
struct MonitorDef { HMONITOR h; RECT r, work; std::string dev; bool primary; };

static BOOL CALLBACK AddMonitor( HMONITOR h, HDC, LPRECT, LPARAM lp )
{
	MONITORINFOEXW mi = {};
	mi.cbSize = sizeof( mi );
	if ( !GetMonitorInfoW( h, &mi ) ) return TRUE;
	( ( std::vector<MonitorDef> * )lp )->push_back( { h, mi.rcMonitor, mi.rcWork, Narrow( mi.szDevice ), ( mi.dwFlags & MONITORINFOF_PRIMARY ) != 0 } );
	return TRUE;
}

static std::vector<MonitorDef> Monitors()
{
	std::vector<MonitorDef> m;
	EnumDisplayMonitors( nullptr, nullptr, AddMonitor, ( LPARAM )&m );
	std::sort( m.begin(), m.end(), []( const MonitorDef &a, const MonitorDef &b ) { return a.r.left != b.r.left ? a.r.left < b.r.left : a.r.top < b.r.top; } );
	return m;
}

static std::string DisplayKey( size_t n ) { return "display_" + std::to_string( n ); }

static HMONITOR PreferredMonitor()
{
	std::vector<MonitorDef> m = Monitors();
	if ( m.size() < 2 ) return nullptr;
	std::string want = g_hub.Setting( DisplayKey( m.size() ) );
	for ( auto &d : m ) if ( d.dev == want ) return d.h;
	return nullptr;
}

// Text wrapped to a width; returns the height used
static int Para( const std::string &text, int x, int y, int px, bool bold, SDL_Color c, int w )
{
	int lineH = ( int )( px * 1.45f ), lines = 0;
	std::string line, word;
	auto flush = [ & ]() { UIText( line, x, y + lines * lineH, px, bold, c, 0, w ); ++lines; line.clear(); };
	for ( size_t i = 0; i <= text.size(); ++i )
	{
		char ch = i < text.size() ? text[ i ] : ' ';
		if ( ch != ' ' ) { word += ch; continue; }
		if ( word.empty() ) continue;
		std::string tryLine = line.empty() ? word : line + " " + word;
		if ( !line.empty() && TextWidth( tryLine, px, bold ) > w ) { flush(); line = word; }
		else line = tryLine;
		word.clear();
	}
	if ( !line.empty() ) flush();
	return lines * lineH;
}

// Changes in the Settings window wait here until Apply (Close throws them away)
static std::map<std::string, std::string> g_pending;

static std::string Cfg( const std::string &k, const std::string &def = "" )
{
	auto it = g_pending.find( k );
	if ( it != g_pending.end() ) return it->second;
	if ( k == "startup" ) return StartupEnabled() ? "1" : "0";
	return g_hub.Setting( k, def );
}

static void CfgSet( const std::string &k, const std::string &v ) { g_pending[ k ] = v; }

static void ApplyUiMode();
static void ApplySettings()
{
	bool ui = false, anchor = false;
	for ( auto &kv : g_pending )
	{
		if ( kv.first == "startup" ) { SetStartup( kv.second == "1" ); continue; }
		g_hub.SetSetting( kv.first, kv.second );
		if ( kv.first == "ui_mode" ) ui = true;
		if ( kv.first == "anchor" || kv.first.compare( 0, 8, "display_" ) == 0 ) anchor = true;
		if ( kv.first == "steamgriddb_key" ) Library::SetSteamGridDbKey( kv.second );
	}
	g_pending.clear();
	if ( ui ) { ApplyUiMode(); anchor = true; }
	if ( anchor )
	{
		if ( g_fullscreen ) ToggleFullscreen();   // leave full screen to move, then re-anchor
		ApplyAnchor();
	}
}

static std::string g_sgdbNote;
static SDL_Rect g_setBar = {};
static int g_setBarMax = 0;
static void DrawSettings( int winW, int winH )
{
	const int footH = 64;
	int viewH = winH - kHeaderH - footH;
	SDL_Rect clip = { 0, kHeaderH, winW, viewH };
	SDL_RenderSetClipRect( g_ren, &clip );
	// wide windows get two columns
	bool twoCol = winW >= 1000;
	int colGap = 48, x = 32, top = kHeaderH + 24 - g_scroll, y = top, w = twoCol ? ( winW - 64 - colGap ) / 2 : winW - 64;
	int leftBottom = 0;
	int uiMode = Cfg( "ui_mode", "pads" ) == "minimal" ? UI_MINIMAL : Cfg( "ui_mode", "pads" ) == "full" ? UI_FULL : UI_PADS;

	UIText( "Interface", x, y, 19, true, kText );
	y += 32;
	{
		static const char *modes[ 3 ] = { "Minimal", "Pads", "Full" };
		static const char *what[ 3 ] = { "Small pad cards, nothing else", "Pad details and the Players page", "Full screen: pads along the anchored edge, game library in the rest" };
		for ( int i = 0; i < 3; ++i )
		{
			SDL_Rect r = { x + i * 120, y, 112, 34 };
			bool sel = uiMode == i;
			FillRound( r.x, r.y, r.w, r.h, 10, sel ? Rgba( 44, 86, 58 ) : ( Hover( r ) ? kCardHi : kCard ) );
			UIText( modes[ i ], r.x + r.w / 2, r.y + 8, 15, sel, sel ? kText : kMuted, 1 );
			g_hits.push_back( { r, HIT_UIMODE, "", i } );
		}
		UIText( what[ uiMode ], x, y + 44, 15, false, kMuted, 0, w );
	}
	y += 80;

	UIText( "Window position", x, y, 19, true, kText );
	y += 32;
	y += Para( "Pin the window to a corner or edge of the screen. At the top or bottom the pads sit in one row; at a side, one column. A corner uses whichever fits bigger.", x, y, 15, false, kMuted, w ) + 12;
	std::string cur = Cfg( "anchor", "none" );
	int curIdx = kAnchorNone;
	for ( int i = 0; i < 9; ++i ) if ( cur == kAnchors[ i ].key ) curIdx = i;
	const int cellW = 112, cellH = 72, gap = 8;
	for ( int i = 0; i < 9; ++i )
	{
		const AnchorDef &d = kAnchors[ i ];
		SDL_Rect r = { x + d.col * ( cellW + gap ), y + d.row * ( cellH + gap ), cellW, cellH };
		bool sel = i == curIdx;
		FillRound( r.x, r.y, r.w, r.h, 10, sel ? Rgba( 44, 86, 58 ) : ( Hover( r ) ? kCardHi : kCard ) );
		// a little screen with the window's spot on it
		int sx = r.x + ( cellW - 46 ) / 2, sy = r.y + 9;
		FillRound( sx, sy, 46, 30, 4, Rgba( 84, 90, 108 ) );
		Fill( sx + 2, sy + 2, 42, 26, kBg );
		int bw = d.col == 1 && d.row != 1 ? 28 : d.row == 1 && d.col != 1 ? 10 : 16;
		int bh = d.col == 1 && d.row != 1 ? 8 : d.row == 1 && d.col != 1 ? 18 : 10;
		int bx = d.col == 0 ? sx + 3 : d.col == 2 ? sx + 43 - bw : sx + ( 46 - bw ) / 2;
		int by = d.row == 0 ? sy + 3 : d.row == 2 ? sy + 27 - bh : sy + ( 30 - bh ) / 2;
		Fill( bx, by, bw, bh, sel ? kAccent : kMuted );
		UIText( d.label, r.x + cellW / 2, r.y + 45, 14, sel, sel ? kText : kMuted, 1, cellW - 8 );
		g_hits.push_back( { r, HIT_ANCHOR, "", i } );
	}
	y += 3 * ( cellH + gap ) + 24;

	{
		std::vector<MonitorDef> mons = Monitors();
		if ( mons.size() >= 2 )
		{
			UIText( "Display", x, y, 19, true, kText );
			y += 32;
			y += Para( "With " + std::to_string( mons.size() ) + " displays connected, Pad Hub goes on the one you pick (a separate choice is kept for 2 and for 3 displays).", x, y, 15, false, kMuted, w ) + 10;
			std::string want = Cfg( DisplayKey( mons.size() ) );
			RECT all = mons[ 0 ].r;
			for ( auto &m : mons ) { all.left = std::min( all.left, m.r.left ); all.top = std::min( all.top, m.r.top ); all.right = std::max( all.right, m.r.right ); all.bottom = std::max( all.bottom, m.r.bottom ); }
			float sc = std::min( 420.0f / std::max< LONG >( 1, all.right - all.left ), 130.0f / std::max< LONG >( 1, all.bottom - all.top ) );
			for ( size_t i = 0; i < mons.size(); ++i )
			{
				const MonitorDef &m = mons[ i ];
				SDL_Rect r = { x + ( int )( ( m.r.left - all.left ) * sc ) + 2, y + ( int )( ( m.r.top - all.top ) * sc ) + 2,
					std::max( 20, ( int )( ( m.r.right - m.r.left ) * sc ) - 4 ), std::max( 20, ( int )( ( m.r.bottom - m.r.top ) * sc ) - 4 ) };
				bool sel = m.dev == want;
				FillRound( r.x, r.y, r.w, r.h, 8, sel ? Rgba( 44, 86, 58 ) : ( Hover( r ) ? kCardHi : kCard ) );
				UIText( std::to_string( i + 1 ), r.x + r.w / 2, r.y + r.h / 2 - 20, 22, true, sel ? kText : kMuted, 1 );
				UIText( std::to_string( m.r.right - m.r.left ) + " x " + std::to_string( m.r.bottom - m.r.top ) + ( m.primary ? "  main" : "" ), r.x + r.w / 2, r.y + r.h / 2 + 8, 12, false, kMuted, 1, r.w - 8 );
				g_hits.push_back( { r, HIT_DISPLAY, m.dev, ( int )mons.size() } );
			}
			y += ( int )( ( all.bottom - all.top ) * sc ) + 12;
			SDL_Rect any = { x, y, 200, 28 };
			bool none = want.empty();
			FillRound( any.x, any.y, any.w, any.h, 14, none ? Rgba( 44, 86, 58 ) : ( Hover( any ) ? kCardHi : Rgba( 44, 48, 60 ) ) );
			UIText( "Wherever it is now", any.x + any.w / 2, any.y + 5, 13, true, kText, 1 );
			g_hits.push_back( { any, HIT_DISPLAY, "", ( int )mons.size() } );
			y += 48;
		}
	}

	if ( twoCol ) { leftBottom = y; x += w + colGap; y = top; }   // second column
	UIText( "Controllers", x, y, 19, true, kText );
	y += 36;
	DrawToggle( x, y, w, Cfg( "pads_off_on_exit", "1" ) == "1", "Turn all pads off when Pad Hub quits", 0 );
	y += 34;
	y += Para( "Wireless Xbox pads power off, and PS4 / PS5 pads on Bluetooth are disconnected, which switches them off. Wired pads can't power off; their light bars go dark.", x + 54, y, 14, false, kMuted, w - 54 ) + 10;
	DrawToggle( x, y, w, Cfg( "keep_led", "1" ) == "1", "Keep light bar colours if a game resets them", 1 );
	y += 42;
	DrawToggle( x, y, w, Cfg( "startup" ) == "1", "Start with Windows", 2 );
	y += 42;

	y += 10;
	UIText( "Cover art", x, y, 19, true, kText );
	y += 32;
	y += Para( "\"Change cover art\" on a game shows covers from SteamGridDB and OpenRetro. SteamGridDB also finds each game's year and cover when you add it. It needs your own free API key: sign in there, copy the key, then paste it here.", x, y, 15, false, kMuted, w ) + 10;
	{
		std::string key = Cfg( "steamgriddb_key" );
		std::string state = key.empty() ? "SteamGridDB key: not set" : "SteamGridDB key: set (ends in " + key.substr( key.size() - std::min<size_t>( 4, key.size() ) ) + ")";
		UIText( state, x, y, 15, true, key.empty() ? kMuted : kText, 0, w );
		y += 28;
		int bx = x;
		const char *labels[ 3 ] = { "Paste key", "Remove", "Get a key" };
		for ( int i = 0; i < 3; ++i )
		{
			if ( i == 1 && key.empty() ) continue;
			SDL_Rect r = { bx, y, i == 2 ? 110 : 100, 30 };
			FillRound( r.x, r.y, r.w, r.h, 15, i == 0 ? ( Hover( r ) ? Rgba( 70, 170, 100 ) : kAccent ) : ( Hover( r ) ? kCardHi : Rgba( 44, 48, 60 ) ) );
			UIText( labels[ i ], r.x + r.w / 2, r.y + 6, 14, true, i == 0 ? Rgba( 10, 30, 14 ) : kText, 1 );
			g_hits.push_back( { r, HIT_SGDB, "", i } );
			bx += r.w + 8;
		}
		y += 38;
		if ( !g_sgdbNote.empty() ) y += Para( g_sgdbNote, x, y, 13, false, kMuted, w ) + 4;
		y += Para( "The key is kept in pad-hub.ini next to Pad Hub, on this PC only.", x, y, 13, false, kMuted, w ) + 12;
	}

	y += 10;
	UIText( "Updates", x, y, 19, true, kText );
	y += 32;
	{
		Update::State st = Update::GetState();
		std::string latest = Update::Latest(), msg = Update::Message();
		UIText( std::string( "This is Pad Hub " ) + Update::Version() + ".", x, y, 15, false, kMuted, 0, w );
		y += 28;
		std::string status, button;
		int action = -1;
		switch ( st )
		{
		case Update::IDLE: button = "Check for updates"; action = 0; break;
		case Update::CHECKING: status = "Checking GitHub for a newer version..."; break;
		case Update::UP_TO_DATE: status = msg.empty() ? "You have the latest version." : msg; button = "Check again"; action = 0; break;
		case Update::AVAILABLE: status = "Version " + latest + " is available."; button = "Download and install (restarts Pad Hub)"; action = 1; break;
		case Update::DOWNLOADING: status = "Downloading version " + latest + "..."; break;
		case Update::READY: status = "Installing version " + latest + ". Pad Hub will restart."; break;
		case Update::FAILED: status = msg; button = "Try again"; action = 0; break;
		}
		if ( action >= 0 )
		{
			int bw = TextWidth( button, 14, true ) + 30;
			SDL_Rect r = { x, y, bw, 30 };
			bool main = action == 1;
			FillRound( r.x, r.y, r.w, r.h, 15, main ? ( Hover( r ) ? Rgba( 70, 170, 100 ) : kAccent ) : ( Hover( r ) ? kCardHi : Rgba( 44, 48, 60 ) ) );
			UIText( button, r.x + bw / 2, r.y + 6, 14, true, main ? Rgba( 10, 30, 14 ) : kText, 1 );
			g_hits.push_back( { r, HIT_UPDATE, "", action } );
			y += 40;
		}
		if ( !status.empty() ) y += Para( status, x, y, 14, st == Update::AVAILABLE, st == Update::FAILED ? kWarn : kText, w ) + 4;
		y += Para( "Your settings, games and covers are kept when it updates.", x, y, 13, false, kMuted, w ) + 12;
	}

	g_contentH = std::max( y, leftBottom ) + g_scroll - kHeaderH + 16;
	g_scroll = std::clamp( g_scroll, 0, std::max( 0, g_contentH - viewH ) );
	if ( g_contentH > viewH )
	{
		// scroll bar on the right (mouse wheel scrolls; click the bar to jump)
		SDL_Rect bar = { winW - 14, kHeaderH + 6, 8, viewH - 12 };
		int thumbH = std::max( 30, bar.h * viewH / g_contentH );
		int thumbY = bar.y + ( bar.h - thumbH ) * g_scroll / std::max( 1, g_contentH - viewH );
		FillRound( bar.x, bar.y, bar.w, bar.h, 4, Rgba( 34, 38, 48 ) );
		FillRound( bar.x, thumbY, bar.w, thumbH, 4, Hover( bar ) ? kText : kMuted );
		g_hits.push_back( { { bar.x - 6, bar.y, bar.w + 12, bar.h }, HIT_SETSCROLL, "", 0 } );
		g_setBar = bar;
		g_setBarMax = g_contentH - viewH;
	}
	int footY = winH - footH;
	g_hits.erase( std::remove_if( g_hits.begin(), g_hits.end(), [ footY ]( const Hit &h ) { return h.r.y + h.r.h < kHeaderH || h.r.y > footY; } ), g_hits.end() );
	SDL_RenderSetClipRect( g_ren, nullptr );

	// Apply and Close stay at the bottom
	Fill( 0, footY, winW, footH, Rgba( 24, 27, 35 ) );
	Fill( 0, footY, winW, 1, Rgba( 44, 48, 60 ) );
	bool changed = !g_pending.empty();
	SDL_Rect close = { winW - 32 - 100, footY + 16, 100, 32 }, apply = { close.x - 12 - 100, footY + 16, 100, 32 };
	FillRound( apply.x, apply.y, apply.w, apply.h, 16, changed ? ( Hover( apply ) ? Rgba( 70, 170, 100 ) : kAccent ) : Rgba( 44, 48, 60 ) );
	UIText( "Apply", apply.x + apply.w / 2, apply.y + 7, 15, true, changed ? Rgba( 10, 30, 14 ) : kMuted, 1 );
	FillRound( close.x, close.y, close.w, close.h, 16, Hover( close ) ? kCardHi : Rgba( 44, 48, 60 ) );
	UIText( "Close", close.x + close.w / 2, close.y + 7, 15, true, kText, 1 );
	g_hits.push_back( { apply, HIT_SETAPPLY, "", 0 } );
	g_hits.push_back( { close, HIT_SETCLOSE, "", 0 } );
	if ( changed ) UIText( "You have changes. Apply saves them; Close without applying throws them away.", 32, footY + 23, 13, false, kMuted, 0, std::max( 0, apply.x - 48 ) );
}

// ---------------------------------------------------------------------------
// Settings window: its own SDL window and renderer. The drawing code works on one set of
// globals, so they're swapped with the Settings window's while it draws or handles input.
// ---------------------------------------------------------------------------

static void SwapSettings()
{
	std::swap( g_ren, g_set.ren );
	std::swap( g_text, g_set.text );
	std::swap( g_hits, g_set.hits );
	std::swap( g_mouseX, g_set.mouseX );
	std::swap( g_mouseY, g_set.mouseY );
	std::swap( g_scroll, g_set.scroll );
	std::swap( g_contentH, g_set.contentH );
	std::swap( g_drawScale, g_set.drawScale );
	std::swap( kHeaderH, g_set.headerH );
	g_set.in = !g_set.in;
}

static void OpenSettings()
{
	if ( g_set.win )
	{
		SDL_ShowWindow( g_set.win );
		SDL_RaiseWindow( g_set.win );
		return;
	}
	float dpi = DpiScale();
	// sized to fit the screen Pad Hub is on (with room for the title bar), centred on it
	MONITORINFO mi = {};
	mi.cbSize = sizeof( mi );
	RECT work = { 0, 0, 1920, 1040 };
	if ( GetMonitorInfoW( MonitorFromWindow( HubHwnd(), MONITOR_DEFAULTTOPRIMARY ), &mi ) ) work = mi.rcWork;
	int ww = work.right - work.left, wh = work.bottom - work.top;
	int sw = std::min( ( int )( 1160 * dpi ), ww * 9 / 10 ), sh = std::min( ( int )( 880 * dpi ), wh * 85 / 100 );
	int sx = work.left + ( ww - sw ) / 2, sy = work.top + std::max( ( int )( 40 * dpi ), ( wh - sh ) / 2 );
	g_set.win = SDL_CreateWindow( "Pad Hub Settings", sx, sy, sw, sh, SDL_WINDOW_RESIZABLE );
	if ( !g_set.win ) { Log( "Settings window failed: %s", SDL_GetError() ); return; }
	g_set.ren = SDL_CreateRenderer( g_set.win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC );
	if ( !g_set.ren ) g_set.ren = SDL_CreateRenderer( g_set.win, -1, 0 );
	if ( !g_set.ren ) { SDL_DestroyWindow( g_set.win ); g_set.win = nullptr; return; }
	SDL_SetWindowMinimumSize( g_set.win, std::min( sw, ( int )( 480 * dpi ) ), std::min( sh, ( int )( 360 * dpi ) ) );
	g_set.hwnd = FindWindowW( L"SDL_app", L"Pad Hub Settings" );
	g_set.scroll = 0;
	g_set.headerH = 0;
	g_set.mouseX = g_set.mouseY = -1;
	SDL_RaiseWindow( g_set.win );
}

static void CloseSettings()
{
	if ( !g_set.win ) return;
	g_pending.clear();   // closed without Apply
	g_sgdbNote.clear();
	for ( auto &kv : g_set.text ) if ( kv.second.tex ) SDL_DestroyTexture( kv.second.tex );
	g_set.text.clear();
	g_set.hits.clear();
	SDL_DestroyRenderer( g_set.ren );
	SDL_DestroyWindow( g_set.win );
	g_set.win = nullptr;
	g_set.ren = nullptr;
	g_set.hwnd = nullptr;
}

static void DrawSettingsWindow()
{
	if ( !g_set.win ) return;
	SwapSettings();
	g_dpiHwnd = g_set.hwnd;
	int outW, outH;
	SDL_GetRendererOutputSize( g_ren, &outW, &outH );
	g_drawScale = DpiScale();
	SDL_RenderSetScale( g_ren, g_drawScale, g_drawScale );
	g_hits.clear();
	SDL_SetRenderDrawBlendMode( g_ren, SDL_BLENDMODE_BLEND );
	SDL_SetRenderDrawColor( g_ren, kBg.r, kBg.g, kBg.b, 255 );
	SDL_RenderClear( g_ren );
	DrawSettings( ( int )( outW / g_drawScale ), ( int )( outH / g_drawScale ) );
	SDL_RenderPresent( g_ren );
	g_dpiHwnd = nullptr;
	SwapSettings();
}

static Uint32 EventWindow( const SDL_Event &e )
{
	switch ( e.type )
	{
	case SDL_WINDOWEVENT: return e.window.windowID;
	case SDL_MOUSEMOTION: return e.motion.windowID;
	case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: return e.button.windowID;
	case SDL_MOUSEWHEEL: return e.wheel.windowID;
	case SDL_KEYDOWN: return e.key.windowID;
	case SDL_TEXTINPUT: return e.text.windowID;
	default: return 0;
	}
}

static void OnMouseDown( int mx, int my );
// true if the event was for the Settings window (and has been handled)
static bool SettingsEvent( const SDL_Event &e )
{
	if ( !g_set.win ) return false;
	Uint32 id = EventWindow( e );
	if ( !id || id != SDL_GetWindowID( g_set.win ) ) return false;
	if ( e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_CLOSE ) { CloseSettings(); return true; }
	if ( e.type == SDL_KEYDOWN && e.key.sym == 27 ) { CloseSettings(); return true; }
	bool clicked = false;
	Hit hit = {};
	SwapSettings();
	if ( e.type == SDL_MOUSEMOTION ) { g_mouseX = ( int )( e.motion.x / g_drawScale ); g_mouseY = ( int )( e.motion.y / g_drawScale ); }
	else if ( e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT )
	{
		int mx = ( int )( e.button.x / g_drawScale ), my = ( int )( e.button.y / g_drawScale );
		for ( auto &h : g_hits ) if ( Inside( h.r, mx, my ) ) { hit = h; clicked = true; break; }
		if ( clicked && hit.kind == HIT_SETSCROLL )   // jump the scroll bar to here
		{
			g_scroll = g_setBarMax * std::clamp( my - g_setBar.y, 0, g_setBar.h ) / std::max( 1, g_setBar.h );
			clicked = false;
		}
	}
	else if ( e.type == SDL_MOUSEWHEEL ) g_scroll -= e.wheel.y * 60;
	else if ( e.type == SDL_WINDOWEVENT && e.window.event == 11 /* SDL_WINDOWEVENT_LEAVE */ ) g_mouseX = g_mouseY = -1;
	SwapSettings();
	if ( clicked )
	{
		// run the click with the main window's globals (it can re-layout the main window)
		std::vector<Hit> saved;
		std::swap( saved, g_hits );
		g_hits.push_back( hit );
		OnMouseDown( hit.r.x, hit.r.y );
		std::swap( saved, g_hits );
	}
	return true;
}

// ---------------------------------------------------------------------------
// Home page in the Full interface: the window fills the screen, the pads sit in a
// strip along the anchored edge, and the rest is the game library.
// ---------------------------------------------------------------------------
static int g_stripSide = 0;     // 0 top, 1 bottom, 2 left, 3 right
static int g_stripAlign = 1;    // along the strip: 0 start, 1 centre, 2 end
static bool g_wasFull = false;
static const int kTileW = 150, kTileImgH = 225, kTileH = 225 + 46, kTileGap = 18;
struct CoverTex { SDL_Texture *tex = nullptr; int w = 0, h = 0; };
static std::unordered_map<std::string, CoverTex> g_covers;
static float g_coverScale = 0;

static CoverTex &Cover( const LibGame &g )
{
	if ( g_coverScale != g_drawScale )
	{
		for ( auto &kv : g_covers ) if ( kv.second.tex ) SDL_DestroyTexture( kv.second.tex );
		g_covers.clear();
		g_coverScale = g_drawScale;
	}
	auto it = g_covers.find( g.image );
	if ( it != g_covers.end() ) return it->second;
	CoverTex c;
	// portrait covers fill the tile; landscape store headers fit its width
	int w = kTileW, h = g.cover ? kTileImgH : kTileW * 215 / 460;
	Image img;
	if ( LoadImageFile( Widen( g.image ), ( int )lroundf( w * g_drawScale ), ( int )lroundf( h * g_drawScale ), img ) )
	{
		c.tex = MakeTexture( img.px.data(), img.w, img.h );
		c.w = w; c.h = h;
	}
	return g_covers[ g.image ] = c;
}

// ---------------------------------------------------------------------------
// Adding / scraping a game: pick a name (or type one), then a SteamGridDB entry (or search
// for something else, or none). In full screen everything here works with a pad, and
// typing uses an on-screen keyboard.
// ---------------------------------------------------------------------------
static std::wstring g_addPath;              // game being added or scraped
static int g_addStep = 0;                   // 0 closed, 1 pick name, 2 pick SteamGridDB entry, 3 typing
static int g_addEdit = -1;                  // library index being scraped again, -1 for a new game
static std::vector<std::string> g_addNames;
static std::string g_addName;               // the name picked
static std::string g_searchTerm;            // what SteamGridDB was searched for (the name, or typed)
static int g_addAppId = 0;                  // from a Steam .url shortcut (new games only)
static int g_typeFor = 0;                   // typing: 0 the name, 1 a SteamGridDB search, 2 a cover search, 3 launch options
static int g_argsGame = -1;                 // launch options being typed for this library index
static std::string g_typeText;
static size_t g_typeCaret = 0;              // where typing goes in g_typeText (byte offset)
static bool g_typeShift = true;
static int g_menuGame = -1;                 // game options menu open for this library index
static int g_coverGame = -1;                // cover art picker open for this library index
static bool g_addMenu = false;              // "+ Add game": Browse... or Pad Hub games on GitHub
static bool g_ghPanel = false;              // Pad Hub games on GitHub
static bool PanelOpen();
static std::string g_coverTerm;             // what the cover sources were searched for
static bool g_padNav = false;               // last input came from a pad: show the focus ring
struct FocusKey { int kind = -1, arg = 0, arg2 = 0; };
static FocusKey g_focus;

static void CloseAdd() { g_addStep = 0; SDL_StopTextInput(); }

static void FinishAdd( int sgdb )
{
	if ( g_addEdit >= 0 ) Library::Update( g_addEdit, g_addName, sgdb );
	else Library::Add( g_addPath, g_addName, sgdb, g_addAppId );
	CloseAdd();
}

// Step 2: which SteamGridDB game it is (skipped without an API key)
static void SearchSteamFor( const std::string &term )
{
	if ( g_hub.Setting( "steamgriddb_key" ).empty() ) { FinishAdd( 0 ); return; }
	g_searchTerm = term;
	Library::Search( term );
	g_addStep = 2;
}

static void StartTyping( int forWhat, const std::string &init )
{
	g_typeFor = forWhat;
	g_typeText = init;
	g_typeCaret = init.size();
	g_typeShift = init.empty() && forWhat != 3;
	g_addStep = 3;
	SDL_StartTextInput();
}

static void FinishTyping()
{
	std::string t = g_typeText;
	while ( !t.empty() && t.back() == ' ' ) t.pop_back();
	while ( !t.empty() && t.front() == ' ' ) t.erase( 0, 1 );
	if ( g_typeFor == 3 )   // launch options (empty clears them)
	{
		SDL_StopTextInput();
		Library::SetArgs( g_argsGame, t );
		g_addStep = 0;
		return;
	}
	if ( t.empty() ) return;
	SDL_StopTextInput();
	if ( g_typeFor == 2 )   // cover art search
	{
		g_addStep = 0;
		g_coverTerm = t;
		Library::FindCovers( g_coverGame, t );
		return;
	}
	if ( g_typeFor == 0 )
	{
		g_addName = t;
		if ( g_addAppId ) FinishAdd( 0 );   // Steam shortcut: looked up by its id
		else SearchSteamFor( t );
	}
	else SearchSteamFor( t );
}

static void TypeBack()   // leave typing without using it
{
	SDL_StopTextInput();
	g_addStep = g_typeFor >= 2 ? 0 : g_typeFor == 0 ? 1 : 2;
}

static void TypeChar( const std::string &c )
{
	if ( g_typeText.size() >= 200 ) return;
	g_typeCaret = std::min( g_typeCaret, g_typeText.size() );
	g_typeText.insert( g_typeCaret, c );
	g_typeCaret += c.size();
}

// caret moves by whole UTF-8 characters
static size_t PrevChar( size_t at ) { if ( !at ) return 0; do --at; while ( at && ( g_typeText[ at ] & 0xC0 ) == 0x80 ); return at; }
static size_t NextChar( size_t at ) { if ( at >= g_typeText.size() ) return g_typeText.size(); do ++at; while ( at < g_typeText.size() && ( g_typeText[ at ] & 0xC0 ) == 0x80 ); return at; }
static void CaretLeft() { g_typeCaret = PrevChar( std::min( g_typeCaret, g_typeText.size() ) ); }
static void CaretRight() { g_typeCaret = NextChar( g_typeCaret ); }

static void TypeBackspace()
{
	g_typeCaret = std::min( g_typeCaret, g_typeText.size() );
	if ( !g_typeCaret ) return;
	size_t from = PrevChar( g_typeCaret );
	g_typeText.erase( from, g_typeCaret - from );
	g_typeCaret = from;
}

static void TypeDelete()
{
	size_t to = NextChar( g_typeCaret );
	if ( to > g_typeCaret ) g_typeText.erase( g_typeCaret, to - g_typeCaret );
}

static void AddGameDialog()
{
	wchar_t file[ MAX_PATH ] = {};
	OPENFILENAMEW ofn = {};
	ofn.lStructSize = sizeof( ofn );
	ofn.lpstrFilter = L"Games and shortcuts (*.exe, *.lnk, *.url)\0*.exe;*.lnk;*.url\0All files\0*.*\0";
	ofn.lpstrFile = file;
	ofn.nMaxFile = MAX_PATH;
	ofn.lpstrTitle = L"Add a game to Pad Hub";
	ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NODEREFERENCELINKS | OFN_NOCHANGEDIR;
	if ( !GetOpenFileNameW( &ofn ) ) return;
	g_addEdit = -1;
	g_addPath = file;
	g_addNames = Library::NameOptions( file, &g_addAppId );
	g_addStep = 1;
}

// "Scrape" from the game options menu: pick the name and SteamGridDB entry again
static void StartScrape( int i )
{
	auto &games = Library::Games();
	if ( i < 0 || i >= ( int )games.size() ) return;
	int urlId = 0;
	g_addEdit = i;
	g_addPath = Widen( games[ i ].path );
	g_addNames = Library::NameOptions( g_addPath, &urlId );
	g_addAppId = 0;   // let the user re-pick the entry
	auto same = [ & ]( const std::string &n ) { return _stricmp( n.c_str(), games[ i ].name.c_str() ) == 0; };
	if ( std::none_of( g_addNames.begin(), g_addNames.end(), same ) ) g_addNames.insert( g_addNames.begin(), games[ i ].name );
	g_addStep = 1;
}

static void PanelButton( const SDL_Rect &r, const std::string &label, HitKind kind, int arg, bool bold = true, int arg2 = 0 )
{
	FillRound( r.x, r.y, r.w, r.h, 10, Hover( r ) ? Rgba( 60, 66, 84 ) : Rgba( 40, 44, 56 ) );
	UIText( label, r.x + 14, r.y + ( r.h - 18 ) / 2, 15, bold, kText, 0, r.w - 28 );
	g_hits.push_back( { r, kind, "", arg, arg2 } );
}

static bool PanelOpen() { return g_addStep || g_menuGame >= 0 || g_coverGame >= 0 || g_addMenu || g_ghPanel; }

static void PanelFrame( int winW, int winH, int w, int h, int &x, int &y )
{
	g_hits.clear();
	Fill( 0, 0, winW, winH, Rgba( 0, 0, 0, 170 ) );
	w = std::min( w, winW - 32 );
	x = ( winW - w ) / 2;
	y = std::max( 16, ( winH - h ) / 2 );
	FillRound( x, y, w, h, 14, Rgba( 30, 33, 42 ) );
}

// "+ Add game": an exe from this PC, or one of the Pad Hub games on GitHub
static void DrawAddMenu( int winW, int winH )
{
	int x, y, w = 420;
	PanelFrame( winW, winH, w, 70 + 3 * 46, x, y );
	w = std::min( w, winW - 32 );
	UIText( "Add a game", x + 20, y + 18, 19, true, kText, 0, w - 40 );
	PanelButton( { x + 20, y + 60, w - 40, 38 }, "Browse... (an exe or shortcut on this PC)", HIT_ADDMENU, 0 );
	PanelButton( { x + 20, y + 106, w - 40, 38 }, "Compatible Pad Hub games via GitHub", HIT_ADDMENU, 1 );
	PanelButton( { x + 20, y + 152, w - 40, 38 }, "Cancel", HIT_ADDMENU, 2, false );
}

static void DrawGitHubPanel( int winW, int winH )
{
	std::vector<Catalog::Entry> list;
	std::string note, inote, iname;
	std::wstring iexe;
	bool done = Catalog::Results( list, note );
	int ist = Catalog::InstallState( inote, iexe, iname );
	int rows = std::max( 1, ( int )list.size() );
	int x, y, w = 560, h = 100 + rows * 58 + 60;
	PanelFrame( winW, winH, w, h, x, y );
	w = std::min( w, winW - 32 );
	UIText( "Pad Hub games on GitHub", x + 20, y + 18, 19, true, kText, 0, w - 40 );
	std::string status = !done ? "Looking at github.com/T3chnobone..." : ist == 1 || ist == 3 ? inote : !note.empty() ? note :
		"Games from github.com/T3chnobone with a Windows release. Pick one to install it.";
	UIText( status, x + 20, y + 48, 13, false, ist == 3 ? kWarn : kMuted, 0, w - 40 );
	int cy = y + 78;
	for ( size_t i = 0; i < list.size(); ++i, cy += 58 )
	{
		const Catalog::Entry &e = list[ i ];
		SDL_Rect r = { x + 20, cy, w - 40, 52 };
		FillRound( r.x, r.y, r.w, r.h, 10, Hover( r ) ? Rgba( 60, 66, 84 ) : Rgba( 40, 44, 56 ) );
		std::string tag = e.installed ? "Installed" : e.compatible ? "Pad Hub ready" : "";
		int tw = tag.empty() ? 0 : TextWidth( tag, 11, true ) + 16;
		UIText( e.name + "  " + e.version, r.x + 14, r.y + 7, 15, true, kText, 0, r.w - 40 - tw );
		UIText( e.about.empty() ? e.repo : e.about, r.x + 14, r.y + 29, 12, false, kMuted, 0, r.w - 28 );
		if ( tw )
		{
			FillRound( r.x + r.w - 12 - tw, r.y + 8, tw, 18, 9, e.installed ? Rgba( 70, 76, 92 ) : kAccent );
			UIText( tag, r.x + r.w - 12 - tw / 2, r.y + 10, 11, true, e.installed ? kText : Rgba( 10, 30, 14 ), 1 );
		}
		g_hits.push_back( { r, HIT_GHGAME, "", ( int )i } );
	}
	SDL_Rect cancel = { x + w - 110, y + h - 46, 90, 30 };
	FillRound( cancel.x, cancel.y, cancel.w, cancel.h, 15, Hover( cancel ) ? kCardHi : Rgba( 44, 48, 60 ) );
	UIText( "Close", cancel.x + cancel.w / 2, cancel.y + 6, 14, true, kText, 1 );
	g_hits.push_back( { cancel, HIT_GHCLOSE, "", 0 } );
}

// A GitHub game finished installing: add it like any other exe (pick its name, then its entry)
static void PollInstall()
{
	std::string note, name;
	std::wstring exe;
	if ( Catalog::InstallState( note, exe, name ) != 2 ) return;
	Catalog::ClearInstall();
	g_ghPanel = false;
	g_addEdit = -1;
	g_addPath = exe;
	g_addNames = Library::NameOptions( exe, &g_addAppId );
	auto same = [ & ]( const std::string &n ) { return _stricmp( n.c_str(), name.c_str() ) == 0; };
	if ( std::none_of( g_addNames.begin(), g_addNames.end(), same ) ) g_addNames.insert( g_addNames.begin(), name );
	g_addStep = 1;
}


// On-screen keyboard rows; the last row is Shift, Space, Delete, Done
static const char *kKeyRows[ 5 ] = { "1234567890", "QWERTYUIOP", "ASDFGHJKL'", "ZXCVBNM-.:", "_=/\\%\"+,;!" };
enum { KEY_CHAR, KEY_SPACE, KEY_DEL, KEY_SHIFT, KEY_DONE, KEY_LEFT, KEY_RIGHT };

static void DrawKeyboard( int x, int y )
{
	const int kw = 40, kh = 38, gap = 6;
	for ( int r = 0; r < 5; ++r )
		for ( int c = 0; kKeyRows[ r ][ c ]; ++c )
		{
			char ch = kKeyRows[ r ][ c ];
			if ( !g_typeShift && ch >= 'A' && ch <= 'Z' ) ch = ( char )( ch - 'A' + 'a' );
			SDL_Rect k = { x + c * ( kw + gap ), y + r * ( kh + gap ), kw, kh };
			FillRound( k.x, k.y, k.w, k.h, 8, Hover( k ) ? Rgba( 70, 78, 98 ) : Rgba( 48, 53, 68 ) );
			UIText( std::string( 1, ch ), k.x + kw / 2, k.y + 9, 16, true, kText, 1 );
			g_hits.push_back( { k, HIT_KEY, "", ( unsigned char )ch, KEY_CHAR } );
		}
	int ry = y + 5 * ( kh + gap );
	struct { const char *label; int w, kind; } last[] = { { "Shift", 2, KEY_SHIFT }, { "\xE2\x86\x90", 1, KEY_LEFT }, { "\xE2\x86\x92", 1, KEY_RIGHT }, { "Space", 2, KEY_SPACE }, { "Delete", 2, KEY_DEL }, { "Done", 2, KEY_DONE } };
	int kx = x;
	for ( auto &l : last )
	{
		SDL_Rect k = { kx, ry, l.w * kw + ( l.w - 1 ) * gap, kh };
		bool on = l.kind == KEY_SHIFT && g_typeShift;
		SDL_Color bg = l.kind == KEY_DONE ? kAccent : on ? Rgba( 90, 100, 130 ) : Hover( k ) ? Rgba( 70, 78, 98 ) : Rgba( 48, 53, 68 );
		FillRound( k.x, k.y, k.w, k.h, 8, bg );
		UIText( l.label, k.x + k.w / 2, k.y + 10, 14, true, l.kind == KEY_DONE ? Rgba( 10, 30, 14 ) : kText, 1 );
		g_hits.push_back( { k, HIT_KEY, "", 0, l.kind } );
		kx += k.w + gap;
	}
}

static void PressKey( int ch, int kind )
{
	switch ( kind )
	{
	case KEY_CHAR: TypeChar( std::string( 1, ( char )ch ) ); if ( g_typeShift && isalpha( ch ) ) g_typeShift = false; break;
	case KEY_SPACE: TypeChar( " " ); g_typeShift = true; break;
	case KEY_DEL: TypeBackspace(); break;
	case KEY_SHIFT: g_typeShift = !g_typeShift; break;
	case KEY_DONE: FinishTyping(); break;
	case KEY_LEFT: CaretLeft(); break;
	case KEY_RIGHT: CaretRight(); break;
	}
}

static void DrawAddPicker( int winW, int winH )
{
	g_hits.clear();   // only the picker is clickable while it's open
	Fill( 0, 0, winW, winH, Rgba( 0, 0, 0, 170 ) );
	bool osk = g_fullscreen || g_padNav;
	const int w = std::min( g_addStep == 3 && osk ? 500 : 460, winW - 32 );
	std::vector<std::pair<int, std::string>> steam;
	bool done = g_addStep == 2 ? Library::SearchResults( steam ) : false;
	int rows = g_addStep == 1 ? ( int )g_addNames.size() + 1 : g_addStep == 2 ? ( int )steam.size() + 2 : 0;
	int h = g_addStep == 3 ? ( osk ? 110 + 60 + 6 * 44 + 74 : 110 + 60 + 64 ) : 110 + rows * 40 + 50;
	int x = ( winW - w ) / 2, y = std::max( 16, ( winH - h ) / 2 );
	FillRound( x, y, w, h, 14, Rgba( 30, 33, 42 ) );
	int cy = y + 18;
	const char *verb = g_addEdit >= 0 ? "Scrape" : "Add";
	if ( g_addStep == 1 )
	{
		UIText( std::string( verb ) + ": what's this game called?", x + 20, cy, 19, true, kText, 0, w - 40 );
		UIText( "Pick a name from the game's folder, exe or file details.", x + 20, cy + 30, 13, false, kMuted, 0, w - 40 );
		cy += 64;
		for ( size_t i = 0; i < g_addNames.size(); ++i, cy += 40 ) PanelButton( { x + 20, cy, w - 40, 34 }, g_addNames[ i ], HIT_PICKNAME, ( int )i );
		PanelButton( { x + 20, cy, w - 40, 34 }, "Type your own name...", HIT_PICKNAME, -2, false );
	}
	else if ( g_addStep == 2 )
	{
		UIText( "Which game is it?", x + 20, cy, 19, true, kText, 0, w - 40 );
		std::string note = !done ? "Searching SteamGridDB for \"" + g_searchTerm + "\"..." : steam.empty() ? "SteamGridDB has nothing called \"" + g_searchTerm + "\"." : "SteamGridDB results for \"" + g_searchTerm + "\". The name stays \"" + g_addName + "\".";
		UIText( note, x + 20, cy + 30, 13, false, kMuted, 0, w - 40 );
		cy += 64;
		for ( size_t i = 0; i < steam.size(); ++i, cy += 40 )
		{
			SDL_Rect r = { x + 20, cy, w - 40, 34 };
			PanelButton( r, steam[ i ].second, HIT_PICKSTEAM, ( int )i );
		}
		PanelButton( { x + 20, cy, w - 40, 34 }, "Search for something else...", HIT_PICKSTEAM, -2, false );
		cy += 40;
		PanelButton( { x + 20, cy, w - 40, 34 }, "None of these (no cover or details)", HIT_PICKSTEAM, -1, false );
	}
	else
	{
		UIText( g_typeFor == 0 ? "Type the game's name" : g_typeFor == 2 ? "Search cover art for" : g_typeFor == 3 ? "Launch options" : "Search SteamGridDB for", x + 20, cy, 19, true, kText, 0, w - 40 );
		cy += 40;
		SDL_Rect box = { x + 20, cy, w - 40, 40 };
		FillRound( box.x, box.y, box.w, box.h, 8, Rgba( 18, 20, 26 ) );
		UIText( g_typeText, box.x + 12, box.y + 10, 17, true, kText, 0, box.w - 30 );
		int cw = TextWidth( g_typeText.substr( 0, std::min( g_typeCaret, g_typeText.size() ) ), 17, true );
		if ( ( SDL_GetTicks() / 500 ) % 2 == 0 ) Fill( box.x + 14 + std::min( cw, box.w - 30 ), box.y + 10, 2, 21, kText );
		cy += 56;
		if ( g_typeFor == 3 ) { UIText( "Like Steam: options are passed to the game; %command% stands for the game.", x + 20, cy - 10, 12, false, kMuted, 0, w - 40 ); cy += 14; }
		if ( osk ) DrawKeyboard( x + ( w - ( 10 * 46 - 6 ) ) / 2, cy );
		else
		{
			UIText( "Press Enter when done.", x + 20, cy, 13, false, kMuted, 0, w - 40 );
			SDL_Rect ok = { x + w - 110, y + h - 46, 90, 30 };
			FillRound( ok.x, ok.y, ok.w, ok.h, 15, Hover( ok ) ? Rgba( 70, 170, 100 ) : kAccent );
			UIText( "Done", ok.x + ok.w / 2, ok.y + 6, 14, true, Rgba( 10, 30, 14 ), 1 );
			g_hits.push_back( { ok, HIT_KEY, "", 0, KEY_DONE } );
		}
	}
	// Back (to the step before) and Cancel
	if ( g_addStep >= 2 )
	{
		SDL_Rect back = { x + 20, y + h - 46, 80, 30 };
		FillRound( back.x, back.y, back.w, back.h, 15, Hover( back ) ? kCardHi : Rgba( 44, 48, 60 ) );
		UIText( "Back", back.x + back.w / 2, back.y + 6, 14, true, kText, 1 );
		g_hits.push_back( { back, HIT_PICKBACK, "", 0 } );
	}
	if ( g_addStep != 3 || osk )
	{
		SDL_Rect cancel = { x + w - 110, y + h - 46, 90, 30 };
		FillRound( cancel.x, cancel.y, cancel.w, cancel.h, 15, Hover( cancel ) ? kCardHi : Rgba( 44, 48, 60 ) );
		UIText( "Cancel", cancel.x + cancel.w / 2, cancel.y + 6, 14, true, kText, 1 );
		g_hits.push_back( { cancel, HIT_PICKCANCEL, "", 0 } );
	}
}

// Game options (B on a game, or right-click): Launch, Scrape, Remove
static void DrawGameMenu( int winW, int winH )
{
	auto &games = Library::Games();
	if ( g_menuGame < 0 || g_menuGame >= ( int )games.size() ) { g_menuGame = -1; return; }
	g_hits.clear();
	Fill( 0, 0, winW, winH, Rgba( 0, 0, 0, 170 ) );
	int w = std::min( 380, winW - 32 ), h = 70 + 6 * 42 + 10;
	int x = ( winW - w ) / 2, y = ( winH - h ) / 2;
	FillRound( x, y, w, h, 14, Rgba( 30, 33, 42 ) );
	UIText( games[ g_menuGame ].name, x + 20, y + 18, 19, true, kText, 0, w - 40 );
	std::string args = games[ g_menuGame ].args;
	std::string items[ 6 ] = { "Launch", "Scrape (pick the name and game again)", "Change cover art",
		args.empty() ? "Launch options..." : "Launch options: " + args, "Remove from library", "Close" };
	for ( int i = 0; i < 6; ++i ) PanelButton( { x + 20, y + 60 + i * 42, w - 40, 36 }, items[ i ], HIT_GMENU, i, i == 0 );
}


// Cover art picker: candidates from SteamGridDB and OpenRetro side by side
static void StartCovers( int i )
{
	auto &games = Library::Games();
	if ( i < 0 || i >= ( int )games.size() ) return;
	g_coverGame = i;
	g_coverTerm = games[ i ].name;
	Library::FindCovers( i, g_coverTerm );
}

struct PickTex { SDL_Texture *tex = nullptr; int w = 0, h = 0; };
static std::unordered_map<std::string, PickTex> g_pickTex;

static PickTex &PickPreview( const CoverPick &pk, int boxW, int boxH )
{
	std::string key = pk.thumb + "@" + std::to_string( ( int )( g_drawScale * 100 ) );
	auto it = g_pickTex.find( key );
	if ( it != g_pickTex.end() ) return it->second;
	if ( g_pickTex.size() > 120 )
	{
		for ( auto &kv : g_pickTex ) if ( kv.second.tex ) SDL_DestroyTexture( kv.second.tex );
		g_pickTex.clear();
	}
	PickTex t;
	int w = boxW, h = pk.portrait ? boxH : boxW * 215 / 460;
	Image img;
	if ( LoadImageFile( Widen( pk.thumb ), ( int )lroundf( w * g_drawScale ), ( int )lroundf( h * g_drawScale ), img ) )
	{
		t.tex = MakeTexture( img.px.data(), img.w, img.h );
		t.w = w; t.h = h;
	}
	return g_pickTex[ key ] = t;
}

static void DrawCoverPicker( int winW, int winH )
{
	auto &games = Library::Games();
	if ( g_coverGame < 0 || g_coverGame >= ( int )games.size() ) { g_coverGame = -1; return; }
	g_hits.clear();
	Fill( 0, 0, winW, winH, Rgba( 0, 0, 0, 170 ) );
	std::vector<CoverPick> picks;
	std::vector<std::string> notes;
	bool done = Library::CoverResults( picks, notes );
	const int tw = 120, th = 180, gap = 14, cellH = th + 34;
	int w = std::min( 6 * ( tw + gap ) - gap + 40, winW - 32 );
	int cols = std::max( 1, ( w - 40 + gap ) / ( tw + gap ) );
	int rows = std::max( 1, ( ( int )picks.size() + cols - 1 ) / cols );
	int maxRows = std::max( 1, ( winH - 260 - ( int )notes.size() * 18 ) / ( cellH + gap ) );
	rows = std::min( rows, maxRows );
	int h = 84 + ( int )notes.size() * 18 + rows * ( cellH + gap ) + 60;
	int x = ( winW - w ) / 2, y = std::max( 16, ( winH - h ) / 2 );
	FillRound( x, y, w, h, 14, Rgba( 30, 33, 42 ) );
	UIText( "Cover art for " + games[ g_coverGame ].name, x + 20, y + 18, 19, true, kText, 0, w - 40 );
	std::string status = !done ? "Looking on SteamGridDB and OpenRetro for \"" + g_coverTerm + "\"..." :
		picks.empty() ? "Nothing found for \"" + g_coverTerm + "\"." : "Pick one. Results for \"" + g_coverTerm + "\".";
	UIText( status, x + 20, y + 48, 13, false, kMuted, 0, w - 40 );
	int cy = y + 72;
	for ( auto &n : notes ) { UIText( n, x + 20, cy, 12, false, Rgba( 220, 170, 90 ), 0, w - 40 ); cy += 18; }
	cy += 6;
	int shown = std::min( ( int )picks.size(), rows * cols );
	for ( int i = 0; i < shown; ++i )
	{
		int cx = x + 20 + ( i % cols ) * ( tw + gap ), ry = cy + ( i / cols ) * ( cellH + gap );
		SDL_Rect cell = { cx, ry, tw, cellH };
		bool hov = Hover( cell );
		if ( hov ) FillRound( cx - 3, ry - 3, tw + 6, th + 6, 10, kAccent );
		FillRound( cx, ry, tw, th, 8, kCard );
		PickTex &t = PickPreview( picks[ i ], tw, th );
		if ( t.tex )
		{
			SDL_FRect dst = { ( float )cx, ( float )( ry + ( th - t.h ) / 2 ), ( float )t.w, ( float )t.h };
			SDL_RenderCopyF( g_ren, t.tex, nullptr, &dst );
		}
		UIText( picks[ i ].source, cx + 2, ry + th + 4, 12, true, kText, 0, tw - 4 );
		UIText( picks[ i ].label, cx + 2, ry + th + 19, 11, false, kMuted, 0, tw - 4 );
		g_hits.push_back( { cell, HIT_COVERPICK, "", i } );
	}
	SDL_Rect more = { x + 20, y + h - 46, 230, 30 };
	FillRound( more.x, more.y, more.w, more.h, 15, Hover( more ) ? kCardHi : Rgba( 44, 48, 60 ) );
	UIText( "Search for a different name...", more.x + more.w / 2, more.y + 6, 14, true, kText, 1 );
	g_hits.push_back( { more, HIT_COVERMORE, "", 0 } );
	SDL_Rect cancel = { x + w - 110, y + h - 46, 90, 30 };
	FillRound( cancel.x, cancel.y, cancel.w, cancel.h, 15, Hover( cancel ) ? kCardHi : Rgba( 44, 48, 60 ) );
	UIText( "Cancel", cancel.x + cancel.w / 2, cancel.y + 6, 14, true, kText, 1 );
	g_hits.push_back( { cancel, HIT_COVERCLOSE, "", 0 } );
}

// ---------------------------------------------------------------------------
// Joining (every interface): a pad that connects picks who's playing straight away
// (left / right through the Players tab, a new player, Guest, or "Turn this pad off"),
// and the bottom face button accepts. In full screen the first player drives the menus;
// if they leave, turn their pad off or unplug it, another joined player presses Start to
// take charge.
// ---------------------------------------------------------------------------
struct JoinState { int stage = 0; int choice = 0; int order = 0; std::string name; bool off = false; };   // stage 0 waiting, 1 choosing, 2 joined
static std::map<std::string, JoinState> g_join;     // by pad id
static std::string g_menuPadId;                     // joined pad that drives the menus
static int g_joinOrder = 0;

static bool JoinActive() { return g_fullscreen && g_uiMode == UI_FULL && g_tab == 0; }

static Pad *PadByInst( SDL_JoystickID inst )
{
	for ( auto &p : g_hub.pads ) if ( p.inst == inst ) return &p;
	return nullptr;
}

static const Pad *MenuPad()
{
	for ( auto &p : g_hub.pads ) if ( p.id == g_menuPadId ) return &p;
	return nullptr;
}

// Who a pad can join as: everyone on the Players tab, then a new player, Guest, and
// "Turn this pad off" (not a player: picking it switches the pad off)
static std::vector<std::string> JoinChoices()
{
	std::vector<std::string> c;
	for ( auto &p : g_hub.people ) c.push_back( p.name );
	c.push_back( "New player" );
	c.push_back( "Guest" );
	c.push_back( "Turn this pad off" );
	return c;
}

static bool Joined( const JoinState &js ) { return js.order > 0 && js.stage >= 1; }   // re-picking still counts

static bool AnyJoined()
{
	for ( auto &kv : g_join ) if ( Joined( kv.second ) ) return true;
	return false;
}

static void StartChoosing( Pad &p, JoinState &js );
static Uint32 g_startTicks = 0;

// A pad that reconnects gets its last player back (by the pad's settings key, for this run)
struct LastPlayer { std::string name; bool menu = false; };
static std::map<std::string, LastPlayer> g_lastPlayer;

// Something full screen is in front: a game (exclusive or borderless) or a presentation
static bool GameInFront()
{
	QUERY_USER_NOTIFICATION_STATE st;
	if ( SUCCEEDED( SHQueryUserNotificationState( &st ) ) && ( st == QUNS_BUSY || st == QUNS_RUNNING_D3D_FULL_SCREEN || st == QUNS_PRESENTATION_MODE ) ) return true;
	HWND fg = GetForegroundWindow();
	if ( !fg || fg == HubHwnd() ) return false;
	RECT r;
	MONITORINFO mi = {};
	mi.cbSize = sizeof( mi );
	if ( !GetWindowRect( fg, &r ) || !GetMonitorInfoW( MonitorFromWindow( fg, MONITOR_DEFAULTTONEAREST ), &mi ) ) return false;
	wchar_t cls[ 64 ] = {};
	GetClassNameW( fg, cls, 64 );
	if ( !wcscmp( cls, L"Progman" ) || !wcscmp( cls, L"WorkerW" ) ) return false;   // the desktop
	return r.left <= mi.rcMonitor.left && r.top <= mi.rcMonitor.top && r.right >= mi.rcMonitor.right && r.bottom >= mi.rcMonitor.bottom;
}

// Pads may pick a player when Pad Hub is the window in front, or when nothing else is
// (the desktop or taskbar). Never while a game or any other program has focus.
static bool PickingAllowed( bool focused )
{
	if ( focused ) return true;
	HWND fg = GetForegroundWindow();
	if ( !fg ) return true;
	if ( g_set.hwnd && fg == g_set.hwnd ) return true;
	wchar_t cls[ 64 ] = {};
	GetClassNameW( fg, cls, 64 );
	return !wcscmp( cls, L"Progman" ) || !wcscmp( cls, L"WorkerW" ) || !wcscmp( cls, L"Shell_TrayWnd" );
}

// Pads that went away are dropped; a pad that just connected picks its player. If the pad
// in charge of the menu leaves, nobody is until another joined player presses Start.
static void TidyJoins()
{
	for ( auto &p : g_hub.pads )   // note who's in charge of the menu, in case that pad drops
		for ( auto &lp : g_lastPlayer ) if ( lp.first == p.key ) lp.second.menu = p.id == g_menuPadId;
	for ( auto it = g_join.begin(); it != g_join.end(); )
	{
		bool there = false;
		for ( auto &p : g_hub.pads ) if ( p.id == it->first ) there = true;
		it = there ? std::next( it ) : g_join.erase( it );
	}
	auto menu = g_join.find( g_menuPadId );
	if ( menu == g_join.end() || !Joined( menu->second ) ) g_menuPadId.clear();
	for ( auto &p : g_hub.pads )
		if ( !g_join.count( p.id ) )
		{
			JoinState &js = g_join[ p.id ];
			auto last = p.key.empty() ? g_lastPlayer.end() : g_lastPlayer.find( p.key );
			bool known = false;
			if ( last != g_lastPlayer.end() )
			{
				// back again (e.g. it dropped mid-game): same player, no picking
				std::vector<std::string> c = JoinChoices();
				known = std::find( c.begin(), c.end() - 1, last->second.name ) != c.end() - 1;
			}
			if ( known )
			{
				js.stage = 2;
				js.name = last->second.name;
				js.order = ++g_joinOrder;
				if ( g_menuPadId.empty() && ( last->second.menu || !AnyJoined() ) ) g_menuPadId = p.id;
				continue;
			}
			StartChoosing( p, js );
			// show the hub so the player can see the choice: never over a game, never taking focus
			HWND h = HubHwnd();
			if ( h && !IsWindowVisible( h ) && SDL_GetTicks() - g_startTicks > 3000 && !GameInFront() ) ShowWindow( h, SW_SHOWNOACTIVATE );
		}
}

static void StartChoosing( Pad &p, JoinState &js )
{
	std::vector<std::string> c = JoinChoices();
	js.stage = 1;
	js.off = false;
	js.choice = ( int )c.size() - 3;   // New player, unless someone free is on the list
	auto it = std::find( c.begin(), c.end(), js.name );
	if ( !js.name.empty() && it != c.end() ) { js.choice = ( int )( it - c.begin() ); return; }
	for ( size_t i = 0; i < g_hub.people.size(); ++i )
	{
		bool taken = false;
		for ( auto &kv : g_join ) if ( kv.first != p.id && kv.second.stage == 2 && kv.second.name == c[ i ] ) taken = true;
		if ( !taken ) { js.choice = ( int )i; return; }
	}
}

static void AcceptJoin( Pad &p, JoinState &js )
{
	std::vector<std::string> c = JoinChoices();
	js.choice = std::clamp( js.choice, 0, ( int )c.size() - 1 );
	if ( js.choice == ( int )c.size() - 1 )   // "Turn this pad off"
	{
		if ( !p.key.empty() ) g_lastPlayer.erase( p.key );
		js = JoinState();
		js.off = true;
		if ( p.id == g_menuPadId ) g_menuPadId.clear();   // someone else takes charge with Start
		g_hub.TurnPadOff( p );
		return;
	}
	if ( js.choice == ( int )c.size() - 3 )   // a new player, added to the Players tab
	{
		std::string name = "Player " + std::to_string( g_hub.people.size() + 1 );
		g_hub.AddPerson( name );
		js.name = name;
	}
	else js.name = c[ js.choice ];
	js.stage = 2;
	if ( !js.order ) js.order = ++g_joinOrder;
	// the only player: in charge of the menu straight away (else the others are asked to press Start)
	if ( g_menuPadId.empty() )
	{
		bool others = false;
		for ( auto &kv : g_join ) if ( kv.first != p.id && Joined( kv.second ) ) others = true;
		if ( !others ) g_menuPadId = p.id;
	}
	TidyJoins();
	if ( !p.key.empty() ) g_lastPlayer[ p.key ] = { js.name, false };
}

// Button names for the pad in control: PlayStation shapes, else letters
static bool IsPlayStation( int type ) { return type == PADTYPE_PS3 || type == PADTYPE_PS4 || type == PADTYPE_PS5; }

static void Line( float x0, float y0, float x1, float y1, float w, SDL_Color c )
{
	float dx = x1 - x0, dy = y1 - y0, len = sqrtf( dx * dx + dy * dy );
	if ( len <= 0 ) return;
	float nx = -dy / len * w / 2, ny = dx / len * w / 2;
	SDL_FPoint q[ 4 ] = { { x0 + nx, y0 + ny }, { x1 + nx, y1 + ny }, { x1 - nx, y1 - ny }, { x0 - nx, y0 - ny } };
	FillQuad( q, c );
}

// One face button drawn as it looks on the pad. b: 0 bottom (A / Cross), 1 right (B / Circle),
// 2 left (X / Square), 3 top (Y / Triangle).
static void ButtonGlyph( float cx, float cy, int b, int type )
{
	if ( IsPlayStation( type ) )
	{
		static const SDL_Color col[ 4 ] = { Rgba( 124, 178, 232 ), Rgba( 255, 102, 102 ), Rgba( 214, 145, 206 ), Rgba( 64, 226, 160 ) };
		FillArc( cx, cy, 0, 13, 0, 360, Rgba( 24, 26, 32 ), Rgba( 24, 26, 32 ) );
		FillArc( cx, cy, 11.5f, 13, 0, 360, Rgba( 90, 96, 112 ), Rgba( 90, 96, 112 ) );
		SDL_Color c = col[ b ];
		if ( b == 0 ) { Line( cx - 5, cy - 5, cx + 5, cy + 5, 2.2f, c ); Line( cx - 5, cy + 5, cx + 5, cy - 5, 2.2f, c ); }
		else if ( b == 1 ) FillArc( cx, cy, 4.2f, 6.4f, 0, 360, c, c );
		else if ( b == 2 ) { Line( cx - 5, cy - 5, cx + 5, cy - 5, 2, c ); Line( cx + 5, cy - 6, cx + 5, cy + 6, 2, c ); Line( cx + 5, cy + 5, cx - 5, cy + 5, 2, c ); Line( cx - 5, cy + 6, cx - 5, cy - 6, 2, c ); }
		else { Line( cx, cy - 6, cx + 6, cy + 4.5f, 2, c ); Line( cx + 6.5f, cy + 4.5f, cx - 6.5f, cy + 4.5f, 2, c ); Line( cx - 6, cy + 4.5f, cx, cy - 6, 2, c ); }
		return;
	}
	if ( type == PADTYPE_UNKNOWN )
	{
		// no idea what's printed on it: a diamond of four dots with this one lit
		static const int dx[ 4 ] = { 0, 9, -9, 0 }, dy[ 4 ] = { 9, 0, 0, -9 };
		static const SDL_Color lit[ 4 ] = { Rgba( 92, 200, 120 ), Rgba( 230, 90, 80 ), Rgba( 80, 140, 240 ), Rgba( 240, 200, 70 ) };
		FillArc( cx, cy, 0, 17, 0, 360, Rgba( 0, 0, 0, 150 ), Rgba( 0, 0, 0, 150 ) );
		for ( int k = 0; k < 4; ++k )
		{
			bool on = k == b;
			SDL_Color c = on ? lit[ k ] : Rgba( 120, 126, 140 );
			FillArc( cx + dx[ k ], cy + dy[ k ], 0, on ? 5.5f : 3.5f, 0, 360, c, c );
		}
		return;
	}
	// Xbox colours; Nintendo and others: plain letters (SDL reports buttons by their printed letter)
	bool xbox = type == PADTYPE_XBOX360 || type == PADTYPE_XBOXONE;
	static const SDL_Color col[ 4 ] = { Rgba( 92, 200, 120 ), Rgba( 230, 90, 80 ), Rgba( 80, 140, 240 ), Rgba( 240, 200, 70 ) };
	SDL_Color bg = xbox ? col[ b ] : Rgba( 70, 74, 88 );
	FillArc( cx, cy, 0, 13, 0, 360, bg, bg );
	static const char *letters[ 4 ] = { "A", "B", "X", "Y" };
	UIText( letters[ b ], ( int )cx, ( int )cy - 9, 15, true, xbox ? Rgba( 16, 18, 24 ) : kText, 1 );
}

static std::string ButtonName( int b, int type )
{
	static const char *ps[ 4 ] = { "Cross", "Circle", "Square", "Triangle" }, *abxy[ 4 ] = { "A", "B", "X", "Y" };
	return IsPlayStation( type ) ? ps[ b ] : abxy[ b ];
}

// Face-button hints, bottom right, in the style of the pad in control
static void DrawHints( int winW, int winH, const std::vector<std::pair<int, std::string>> &hints, int type )
{
	int x = winW - 20, y = winH - 40;
	for ( int i = ( int )hints.size() - 1; i >= 0; --i )
	{
		const std::string &label = hints[ i ].second;
		int tw = TextWidth( label, 15, true );
		x -= tw;
		UIText( label, x, y + 4, 15, true, kText );
		x -= 34;
		ButtonGlyph( ( float )( x + 13 ), ( float )( y + 13 ), hints[ i ].first, type );
		x -= 24;
	}
}

// ---------------------------------------------------------------------------
// Pad navigation (Full interface, Home page, while Pad Hub has focus)
// ---------------------------------------------------------------------------
static bool NavActive() { return JoinActive() && !g_menuPadId.empty(); }   // mouse only outside full screen

static bool Navigable( const Hit &h )
{
	if ( PanelOpen() ) return true;   // everything in an open panel
	return h.kind == HIT_GADD || h.kind == HIT_GLAUNCH;
}

static int FocusIndex()
{
	for ( size_t i = 0; i < g_hits.size(); ++i )
		if ( Navigable( g_hits[ i ] ) && g_hits[ i ].kind == g_focus.kind && g_hits[ i ].arg == g_focus.arg && g_hits[ i ].arg2 == g_focus.arg2 ) return ( int )i;
	return -1;
}

static void FocusOn( const Hit &h ) { g_focus.kind = h.kind; g_focus.arg = h.arg; g_focus.arg2 = h.arg2; }

static bool FocusFirst()
{
	for ( auto &h : g_hits ) if ( Navigable( h ) ) { FocusOn( h ); return true; }
	return false;
}

static void MoveFocus( int dx, int dy )
{
	int cur = FocusIndex();
	if ( cur < 0 ) { FocusFirst(); return; }
	const SDL_Rect &c = g_hits[ cur ].r;
	float cx = c.x + c.w / 2.0f, cy = c.y + c.h / 2.0f;
	int best = -1;
	float bestScore = 1e9f;
	for ( size_t i = 0; i < g_hits.size(); ++i )
	{
		if ( ( int )i == cur || !Navigable( g_hits[ i ] ) ) continue;
		const SDL_Rect &r = g_hits[ i ].r;
		float ex = r.x + r.w / 2.0f - cx, ey = r.y + r.h / 2.0f - cy;
		float along = dx ? ex * dx : ey * dy, across = fabsf( dx ? ey : ex );
		if ( along <= 1 ) continue;
		float score = along + across * 2.5f;
		if ( score < bestScore ) { bestScore = score; best = ( int )i; }
	}
	if ( best >= 0 ) FocusOn( g_hits[ best ] );
}

static void OnMouseDown( int mx, int my );
static void ActivateFocus()
{
	int cur = FocusIndex();
	if ( cur < 0 ) { FocusFirst(); return; }
	const SDL_Rect r = g_hits[ cur ].r;
	OnMouseDown( r.x + r.w / 2, r.y + r.h / 2 );
}

// SDL buttons: 0 A (bottom), 1 B (right), 2 X (left), 3 Y (top), 6 Start, 11-14 d-pad
static void PadButton( int b )
{
	g_padNav = true;
	g_mouseX = g_mouseY = -1;   // no mouse hover while the pad drives
	if ( b == 11 ) MoveFocus( 0, -1 );
	else if ( b == 12 ) MoveFocus( 0, 1 );
	else if ( b == 13 ) MoveFocus( -1, 0 );
	else if ( b == 14 ) MoveFocus( 1, 0 );
	else if ( b == 0 ) ActivateFocus();
	else if ( g_addStep == 3 )
	{
		if ( b == 1 ) { if ( g_typeText.empty() ) TypeBack(); else TypeBackspace(); }
		else if ( b == 2 ) PressKey( 0, KEY_SPACE );
		else if ( b == 3 || b == 6 ) FinishTyping();
		else if ( b == 9 ) CaretLeft();    // left shoulder
		else if ( b == 10 ) CaretRight();  // right shoulder
	}
	else if ( b == 1 )
	{
		if ( g_addStep == 2 ) g_addStep = 1;
		else if ( g_addStep == 1 ) CloseAdd();
		else if ( g_menuGame >= 0 ) g_menuGame = -1;
		else if ( g_coverGame >= 0 ) g_coverGame = -1;
		else if ( g_ghPanel ) g_ghPanel = false;
		else if ( g_addMenu ) g_addMenu = false;
		else
		{
			int cur = FocusIndex();
			if ( cur >= 0 && g_hits[ cur ].kind == HIT_GLAUNCH ) g_menuGame = g_hits[ cur ].arg;
		}
	}
}

// Every pad press in full screen: joining, picking who's playing, then (for the pad
// in control) the menus. Back / Select leaves.
// Pad presses for joining (any interface): a new pad picks its player while Pad Hub or the
// desktop is in front (never while a game has focus). Everything else needs Pad Hub focused: Start to join again, Start
// to take charge of the menu when nobody is, Start to pick a different player, Back to
// leave, and (full screen, for the pad in charge) the menus.
static void JoinButton( SDL_JoystickID inst, int b, bool focused )
{
	Pad *p = PadByInst( inst );
	if ( !p ) return;
	TidyJoins();
	JoinState &js = g_join[ p->id ];
	if ( js.stage == 1 && !PickingAllowed( focused ) ) return;   // a game is in front: its buttons aren't for us
	if ( js.stage == 1 )
	{
		int n = ( int )JoinChoices().size();
		if ( b == 13 ) js.choice = ( js.choice + n - 1 ) % n;
		else if ( b == 14 ) js.choice = ( js.choice + 1 ) % n;
		else if ( b == 0 ) AcceptJoin( *p, js );
		else if ( b == 1 && js.order ) js.stage = 2;   // back out of re-picking
		return;
	}
	if ( !focused ) return;
	if ( js.stage == 0 )
	{
		if ( b == 6 ) { js.order = 0; StartChoosing( *p, js ); }
		return;
	}
	bool panel = PanelOpen();
	if ( b == 4 && !panel )   // Back / Select: leave
	{
		js.stage = 0; js.order = 0;
		if ( !p->key.empty() ) g_lastPlayer.erase( p->key );
		if ( p->id == g_menuPadId ) g_menuPadId.clear();
		return;
	}
	if ( b == 6 && g_menuPadId.empty() ) { g_menuPadId = p->id; return; }   // take charge of the menu
	if ( p->id != g_menuPadId ) { if ( b == 6 ) StartChoosing( *p, js ); return; }
	if ( b == 6 && !panel ) { StartChoosing( *p, js ); return; }   // Start: pick a different player
	if ( NavActive() ) PadButton( b );
}

// Focus ring and button hints, drawn last
static void DrawPadOverlay( int winW, int winH )
{
	if ( JoinActive() && g_menuPadId.empty() && !g_hub.pads.empty() )
	{
		std::string t = AnyJoined() ? "Press Start to take charge of the menu" : "Pick a player on a controller to join";
		int tw = TextWidth( t, 15, true );
		FillRound( winW - tw - 44, winH - 46, tw + 28, 32, 16, Rgba( 0, 0, 0, 150 ) );
		UIText( t, winW - 30 - tw, winH - 39, 15, true, kText );
	}
	if ( !JoinActive() || ( !NavActive() && !g_padNav ) ) return;
	if ( g_padNav )
	{
		int cur = FocusIndex();
		if ( cur < 0 && FocusFirst() ) cur = FocusIndex();
		if ( cur >= 0 )
		{
			SDL_Rect r = g_hits[ cur ].r;
			SDL_Color c = Rgba( 120, 220, 255 );
			Fill( r.x - 4, r.y - 4, r.w + 8, 3, c );
			Fill( r.x - 4, r.y + r.h + 1, r.w + 8, 3, c );
			Fill( r.x - 4, r.y - 4, 3, r.h + 8, c );
			Fill( r.x + r.w + 1, r.y - 4, 3, r.h + 8, c );
		}
	}
	std::vector<std::pair<int, std::string>> hints;
	if ( g_addStep == 3 ) hints = { { 0, "Type" }, { 1, "Delete" }, { 2, "Space" }, { 3, "Done" } };
	else if ( PanelOpen() ) hints = { { 0, "Select" }, { 1, "Back" } };
	else
	{
		int cur = FocusIndex();
		bool onAdd = cur >= 0 && g_hits[ cur ].kind == HIT_GADD;
		hints = onAdd ? std::vector<std::pair<int, std::string>>{ { 0, "Add game" } } : std::vector<std::pair<int, std::string>>{ { 0, "Launch" }, { 1, "Options" } };
	}
	const Pad *mp = MenuPad();
	if ( mp ) DrawHints( winW, winH, hints, mp->type );
}

static std::string Initials( const std::string &name )
{
	std::string o;
	bool start = true;
	for ( char c : name )
	{
		if ( isalnum( ( unsigned char )c ) ) { if ( start && o.size() < 3 ) o += ( char )toupper( ( unsigned char )c ); start = false; }
		else start = true;
	}
	return o.empty() ? "?" : o;
}

static void DrawLibrary( const SDL_Rect &area )
{
	SDL_RenderSetClipRect( g_ren, &area );
	auto &games = Library::Games();
	int x0 = area.x + 24, y = area.y + 18 - g_scroll;
	UIText( "Game library", x0, y, 19, true, kText );
	int tx = x0 + TextWidth( "Game library", 19, true ) + 14;
	std::vector<std::string> running = g_hub.AppNames();
	auto visibleHit = [ & ]( SDL_Rect r, HitKind k, int arg ) {
		int top = std::max( r.y, area.y ), bot = std::min( r.y + r.h, area.y + area.h );
		if ( bot > top ) g_hits.push_back( { { r.x, top, r.w, bot - top }, k, "", arg } );
	};
	{
		// small "+ Add game" button beside the heading
		SDL_Rect add = { tx, y + 1, 104, 26 };
		bool hov = Hover( add ) && Inside( area, g_mouseX, g_mouseY );
		FillRound( add.x, add.y, add.w, add.h, 13, hov ? Rgba( 70, 170, 100 ) : kAccent );
		UIText( "+ Add game", add.x + add.w / 2, add.y + 4, 13, true, Rgba( 10, 30, 14 ), 1 );
		visibleHit( add, HIT_GADD, 0 );
		tx += add.w + 14;
	}
	UIText( std::to_string( games.size() ) + ( games.size() == 1 ? " game" : " games" ) + "  \xC2\xB7  click a game to start it",
		tx, y + 5, 13, false, kMuted, 0, std::max( 0, area.x + area.w - tx - 24 ) );
	y += 44;
	int cols = std::max( 1, ( area.w - 48 + kTileGap ) / ( kTileW + kTileGap ) );
	for ( int i = 1; i <= ( int )games.size(); ++i )
	{
		int k = i - 1;
		int tx2 = x0 + ( k % cols ) * ( kTileW + kTileGap ), ty = y + ( k / cols ) * ( kTileH + kTileGap );
		int tx = tx2;
		SDL_Rect tile = { tx, ty, kTileW, kTileH }, img = { tx, ty, kTileW, kTileImgH };
		if ( ty > area.y + area.h || ty + kTileH < area.y ) continue;
		bool hov = Hover( tile ) && Inside( area, g_mouseX, g_mouseY );
		const LibGame &g = games[ i - 1 ];
		if ( hov ) FillRound( img.x - 3, img.y - 3, img.w + 6, img.h + 6, 12, kAccent );
		FillRound( img.x, img.y, img.w, img.h, 10, kCard );
		CoverTex *c = g.image.empty() ? nullptr : &Cover( g );
		if ( c && c->tex )
		{
			SDL_FRect dst = { ( float )img.x, ( float )( img.y + ( g.cover ? 0 : ( img.h - c->h ) / 2 ) ), ( float )c->w, ( float )c->h };
			SDL_RenderCopyF( g_ren, c->tex, nullptr, &dst );
		}
		else
		{
			UIText( Initials( g.name ), img.x + img.w / 2, img.y + img.h / 2 - 30, 40, true, Rgba( 120, 128, 150 ), 1 );
			if ( !g.looked ) UIText( "Looking up...", img.x + img.w / 2, img.y + img.h / 2 + 30, 11, false, kMuted, 1, img.w - 8 );
		}
		bool on = false;
		for ( auto &a : running ) if ( _stricmp( a.c_str(), g.name.c_str() ) == 0 ) on = true;
		if ( on ) { FillRound( img.x + 8, img.y + 8, 64, 20, 10, kAccent ); UIText( "Running", img.x + 40, img.y + 11, 11, true, Rgba( 10, 30, 14 ), 1 ); }
		if ( hov )
		{
			FillRound( img.x + img.w / 2 - 40, img.y + img.h - 40, 80, 28, 14, kAccent );
			UIText( "Launch", img.x + img.w / 2, img.y + img.h - 35, 14, true, Rgba( 10, 30, 14 ), 1 );
			SDL_Rect del = { img.x + img.w - 30, img.y + 6, 24, 24 };
			FillRound( del.x, del.y, del.w, del.h, 12, Hover( del ) ? Rgba( 160, 60, 60 ) : Rgba( 20, 22, 28, 220 ) );
			UIText( "x", del.x + 12, del.y + 3, 14, true, kText, 1 );
			visibleHit( del, HIT_GDEL, i - 1 );   // before the tile, so it wins
		}
		UIText( g.name, tx + 2, ty + kTileImgH + 6, 13, true, kText, 0, kTileW - 4 );
		std::string sub = !g.developer.empty() || !g.year.empty() ? g.developer + ( g.year.empty() || g.developer.empty() ? g.year : "  \xC2\xB7  " + g.year ) : ( g.looked ? "" : "" );
		UIText( sub, tx + 2, ty + kTileImgH + 25, 11, false, kMuted, 0, kTileW - 4 );
		visibleHit( tile, HIT_GLAUNCH, i - 1 );
	}
	int rows = ( ( int )games.size() + cols - 1 ) / cols;
	g_contentH = 62 + rows * ( kTileH + kTileGap ) + 10;
	g_scroll = std::clamp( g_scroll, 0, std::max( 0, g_contentH - area.h ) );
	SDL_RenderSetClipRect( g_ren, nullptr );
}

static void DrawCard( Pad &p, int x, int y, Uint32 now );
static void DrawJoinCard( Pad &p, int x, int y, Uint32 now )
{
	JoinState &js = g_join[ p.id ];
	if ( js.stage == 2 )
	{
		DrawCard( p, x, y, now );
		bool menu = p.id == g_menuPadId && g_fullscreen;
		std::string label = js.name + ( menu ? "  \xC2\xB7  menus" : "" );
		int w = std::min( kCardW - 16, TextWidth( label, 12, true ) + 18 );
		FillRound( x + 8, y + 8, w, 22, 11, menu ? Rgba( 230, 190, 70 ) : kAccent );
		UIText( label, x + 8 + w / 2, y + 12, 12, true, Rgba( 16, 18, 24 ), 1, w - 10 );
		return;
	}
	FillRound( x, y, kCardW, kCardH, 10, js.stage == 1 ? kCardHi : Rgba( 24, 26, 33 ) );
	int ix = x + ( kCardW - kImgW ) / 2, iy = y + 8;
	if ( SDL_Texture *pic = g_pics[ PicFor( p.type ) ] )
	{
		SDL_Rect dst = { ix, iy, kImgW, kImgH };
		SDL_SetTextureAlphaMod( pic, js.stage == 1 ? 255 : 60 );
		SDL_RenderCopy( g_ren, pic, nullptr, &dst );
		SDL_SetTextureAlphaMod( pic, 255 );
	}
	int ty = iy + kImgH + 6, w = kCardW - 20;
	if ( js.stage == 0 )
	{
		bool blink = ( now / 700 ) % 2 == 0;
		UIText( js.off ? "Turned off  \xC2\xB7  Start to join" : "Press Start to Join", x + kCardW / 2, ty + 2, 15, true, blink ? kText : kMuted, 1, w );
		UIText( p.type == PADTYPE_XBOXONE ? "Xbox One / Series" : Hub::TypeName( p.type ), x + kCardW / 2, ty + 24, 11, false, kMuted, 1, w );
		return;
	}
	std::vector<std::string> c = JoinChoices();
	js.choice = std::clamp( js.choice, 0, ( int )c.size() - 1 );
	UIText( "<", x + 14, ty, 18, true, kMuted, 1 );
	UIText( ">", x + kCardW - 14, ty, 18, true, kMuted, 1 );
	bool offPick = js.choice == ( int )c.size() - 1;
	UIText( c[ js.choice ], x + kCardW / 2, ty + 2, 15, true, offPick ? kWarn : kText, 1, kCardW - 56 );
	UIText( ButtonName( 0, p.type ) + ( offPick ? " to turn it off" : " to pick" ) + ( js.order ? "  \xC2\xB7  " + ButtonName( 1, p.type ) + " to keep " + js.name : "" ), x + kCardW / 2, ty + 26, 11, false, kMuted, 1, w );
}

static void DrawHome( int winW, int winH, Uint32 now )
{
	int n = ( int )g_hub.pads.size();
	bool row = g_stripSide <= 1;
	int top = kHeaderH, availH = winH - kHeaderH;
	int stripH = kCardH + 2 * kGap, stripW = kCardW + 2 * kGap;
	SDL_Rect strip, lib;
	if ( row )
	{
		strip = { 0, g_stripSide == 0 ? top : winH - stripH, winW, stripH };
		lib = { 0, g_stripSide == 0 ? top + stripH : top, winW, availH - stripH };
	}
	else
	{
		strip = { g_stripSide == 2 ? 0 : winW - stripW, top, stripW, availH };
		lib = { g_stripSide == 2 ? stripW : 0, top, winW - stripW, availH };
	}
	Fill( strip.x, strip.y, strip.w, strip.h, Rgba( 13, 15, 20 ) );
	SDL_RenderSetClipRect( g_ren, &strip );
	if ( n == 0 )
		UIText( "No controllers connected", strip.x + strip.w / 2, strip.y + strip.h / 2 - 10, 15, true, kMuted, 1, strip.w - 16 );
	int total = row ? n * kCardW + ( n - 1 ) * kGap : n * kCardH + ( n - 1 ) * kGap;
	int span = row ? strip.w : strip.h;
	int start = g_stripAlign == 0 ? kGap : g_stripAlign == 2 ? span - kGap - total : ( span - total ) / 2;
	start = std::max( kGap, start );
	for ( int i = 0; i < n; ++i )
	{
		int cx = row ? strip.x + start + i * ( kCardW + kGap ) : strip.x + kGap;
		int cy = row ? strip.y + kGap : strip.y + start + i * ( kCardH + kGap );
		DrawJoinCard( g_hub.pads[ i ], cx, cy, now );
	}
	SDL_RenderSetClipRect( g_ren, nullptr );
	DrawLibrary( lib );
	g_hits.erase( std::remove_if( g_hits.begin(), g_hits.end(), []( const Hit &h ) { return h.r.y + h.r.h < kHeaderH; } ), g_hits.end() );
	DrawHeader( winW );
	if ( g_addStep ) DrawAddPicker( winW, winH );
	else if ( g_menuGame >= 0 ) DrawGameMenu( winW, winH );
	else if ( g_coverGame >= 0 ) DrawCoverPicker( winW, winH );
	else if ( g_ghPanel ) DrawGitHubPanel( winW, winH );
	else if ( g_addMenu ) DrawAddMenu( winW, winH );
	DrawPadOverlay( winW, winH );
}

// Card and header sizes for the interface size picked in Settings
static void ApplyUiMode()
{
	std::string m = g_hub.Setting( "ui_mode", "pads" );
	g_uiMode = m == "minimal" ? UI_MINIMAL : m == "full" ? UI_FULL : UI_PADS;
	bool mini = g_uiMode == UI_MINIMAL, compact = CompactCards();
	kCardW = compact ? 180 : 260;
	kCardH = compact ? 176 : 328;
	kImgW = compact ? 156 : 236;
	kImgH = compact ? 117 : 177;
	kHeaderH = mini ? 44 : 64;
	kMinW = mini ? 280 : 420;
	g_picScale = 0;   // reload the pictures at the new size
	if ( g_tab == 1 && mini ) g_tab = 0;
}

static void CommitEdit()
{
	if ( g_editPerson < 0 ) return;
	std::string t = g_editText;
	while ( !t.empty() && t.back() == ' ' ) t.pop_back();
	if ( !t.empty() ) g_hub.RenamePerson( g_editPerson, t );
	g_editPerson = -1;
	SDL_StopTextInput();
}

static void StartEdit( int person, const std::string &text )
{
	CommitEdit();
	g_editPerson = person;
	g_editText = text;
	SDL_StartTextInput();
}

static void Draw( Uint32 now )
{
	int outW, outH;
	SDL_GetRendererOutputSize( g_ren, &outW, &outH );
	g_drawScale = DpiScale() * g_uiScale;
	SDL_RenderSetScale( g_ren, g_drawScale, g_drawScale );
	if ( g_picScale != g_drawScale ) LoadPics( g_drawScale );
	int winW = ( int )( outW / g_drawScale ), winH = ( int )( outH / g_drawScale );   // drawing is in 96-DPI units
	g_hits.clear();
	SDL_SetRenderDrawBlendMode( g_ren, SDL_BLENDMODE_BLEND );
	SDL_SetRenderDrawColor( g_ren, kBg.r, kBg.g, kBg.b, 255 );
	SDL_RenderClear( g_ren );

	if ( g_tab == 0 && g_uiMode == UI_FULL ) { DrawHome( winW, winH, now ); return; }
	if ( g_tab == 1 || g_tab == 2 )
	{
		if ( g_tab == 1 ) DrawPeople( winW, winH );
		else DrawSettings( winW, winH );
		DrawHeader( winW );
		return;
	}
	int n = ( int )g_hub.pads.size();
	int cols = g_layout == LAYOUT_ROW ? std::max( 1, n ) : g_layout == LAYOUT_COLUMN ? 1 : std::max( 1, ( winW - kGap ) / ( kCardW + kGap ) );
	int rows = ( n + cols - 1 ) / cols;
	int gridW = cols * kCardW + ( cols - 1 ) * kGap;
	int viewH = winH - kHeaderH;
	bool horiz = g_layout == LAYOUT_ROW;   // one row scrolls sideways
	g_contentH = horiz ? gridW + 2 * kGap : rows * ( kCardH + kGap ) + kGap;
	g_scroll = std::clamp( g_scroll, 0, std::max( 0, g_contentH - ( horiz ? winW : viewH ) ) );
	int x0 = std::max( kGap, ( winW - gridW ) / 2 ) - ( horiz ? g_scroll : 0 );
	int scrollY = horiz ? 0 : g_scroll;

	SDL_Rect clip = { 0, kHeaderH, winW, viewH };
	SDL_RenderSetClipRect( g_ren, &clip );
	if ( n == 0 )
	{
		UIText( "No controllers connected", winW / 2, kHeaderH + 60, 18, true, kText, 1, winW - 24 );
		UIText( "Plug a pad in or pair it over Bluetooth.", winW / 2, kHeaderH + 90, 13, false, kMuted, 1, winW - 24 );
	}
	for ( int i = 0; i < n; ++i )
	{
		int cx = x0 + ( i % cols ) * ( kCardW + kGap );
		int cy = kHeaderH + kGap + ( i / cols ) * ( kCardH + kGap ) - scrollY;
		if ( cy > winH || cy + kCardH < kHeaderH || cx > winW || cx + kCardW < 0 ) continue;
		DrawJoinCard( g_hub.pads[ i ], cx, cy, now );
	}
	// hits under the header are not clickable
	g_hits.erase( std::remove_if( g_hits.begin(), g_hits.end(), []( const Hit &h ) { return h.r.y + h.r.h < kHeaderH; } ), g_hits.end() );
	SDL_RenderSetClipRect( g_ren, nullptr );
	DrawHeader( winW );
}

static void CommitEdit();
static void OnMouseDown( int mx, int my )
{
	for ( auto &h : g_hits )
	{
		if ( !Inside( h.r, mx, my ) ) continue;
		if ( h.kind != HIT_PNAME ) CommitEdit();
		switch ( h.kind )
		{
		case HIT_TAB:
			if ( h.arg == 2 ) { OpenSettings(); return; }   // Settings has its own window
			g_tab = h.arg; g_scroll = 0; return;
		case HIT_DISPLAY: CfgSet( DisplayKey( ( size_t )h.arg ), h.pad ); return;
		case HIT_SETAPPLY: ApplySettings(); return;
		case HIT_SETCLOSE: CloseSettings(); return;
		case HIT_UPDATE: if ( h.arg == 0 ) Update::Check(); else Update::Install(); return;
		case HIT_PSCROLL: g_peopleScrollX = std::clamp( g_peopleScrollX + h.arg * 252, 0, g_peopleScrollMax ); return;
		case HIT_ANCHOR:
			CfgSet( "anchor", kAnchors[ h.arg ].key );
			return;
		case HIT_UIMODE:
		{
			static const char *keys[ 3 ] = { "minimal", "pads", "full" };
			CfgSet( "ui_mode", keys[ h.arg ] );
			return;
		}
		case HIT_GADD: g_addMenu = true; return;
		case HIT_ADDMENU:
			g_addMenu = false;
			if ( h.arg == 0 ) AddGameDialog();
			else if ( h.arg == 1 ) { g_ghPanel = true; Catalog::ClearInstall(); Catalog::Refresh(); }
			return;
		case HIT_GHGAME: Catalog::Install( h.arg ); return;
		case HIT_GHCLOSE: g_ghPanel = false; return;
		case HIT_FULLSCREEN: ToggleFullscreen(); return;
		case HIT_PICKNAME:
			if ( h.arg == -2 ) { StartTyping( 0, "" ); return; }
			g_addName = g_addNames[ h.arg ];
			if ( g_addAppId ) FinishAdd( 0 );   // Steam shortcut: looked up by its id
			else SearchSteamFor( g_addName );
			return;
		case HIT_PICKSTEAM:
		{
			if ( h.arg == -2 ) { StartTyping( 1, g_addName ); return; }
			std::vector<std::pair<int, std::string>> steam;
			Library::SearchResults( steam );
			FinishAdd( h.arg >= 0 && h.arg < ( int )steam.size() ? steam[ h.arg ].first : 0 );
			return;
		}
		case HIT_PICKBACK: if ( g_addStep == 3 ) TypeBack(); else g_addStep = 1; return;
		case HIT_PICKCANCEL: CloseAdd(); return;
		case HIT_KEY: PressKey( h.arg, h.arg2 ); return;
		case HIT_GMENU:
		{
			int g = g_menuGame;
			g_menuGame = -1;
			if ( h.arg == 0 ) Library::Launch( g );
			else if ( h.arg == 1 ) StartScrape( g );
			else if ( h.arg == 2 ) StartCovers( g );
			else if ( h.arg == 3 ) { g_argsGame = g; StartTyping( 3, Library::Games()[ g ].args ); }
			else if ( h.arg == 4 ) Library::Remove( g );
			return;
		}
		case HIT_COVERPICK:
		{
			std::vector<CoverPick> picks;
			std::vector<std::string> notes;
			Library::CoverResults( picks, notes );
			if ( h.arg >= 0 && h.arg < ( int )picks.size() ) Library::UseCover( g_coverGame, picks[ h.arg ] );
			g_coverGame = -1;
			return;
		}
		case HIT_COVERMORE: StartTyping( 2, g_coverTerm ); return;
		case HIT_COVERCLOSE: g_coverGame = -1; return;
		case HIT_SGDB:
			if ( h.arg == 0 )
			{
				std::string k = ClipboardText(), key;
				for ( char c : k ) if ( isalnum( ( unsigned char )c ) ) key += c;
				if ( key.size() >= 16 && key.size() <= 128 ) { CfgSet( "steamgriddb_key", key ); g_sgdbNote = "Key pasted. Press Apply to save it."; }
				else g_sgdbNote = "The clipboard doesn't hold an API key. Copy it from SteamGridDB first.";
			}
			else if ( h.arg == 1 ) { CfgSet( "steamgriddb_key", "" ); g_sgdbNote = "Key removed. Press Apply to save that."; }
			else ShellExecuteW( nullptr, L"open", L"https://www.steamgriddb.com/profile/preferences/api", nullptr, nullptr, SW_SHOWNORMAL );
			return;
		case HIT_GLAUNCH: Library::Launch( h.arg ); return;
		case HIT_GDEL: Library::Remove( h.arg ); return;
		case HIT_TOGGLE:
			if ( h.arg == 0 ) CfgSet( "pads_off_on_exit", Cfg( "pads_off_on_exit", "1" ) == "1" ? "0" : "1" );
			else if ( h.arg == 1 ) CfgSet( "keep_led", Cfg( "keep_led", "1" ) == "1" ? "0" : "1" );
			else CfgSet( "startup", Cfg( "startup" ) == "1" ? "0" : "1" );
			return;
		case HIT_PADD:
			g_hub.AddPerson( "Player " + std::to_string( g_hub.people.size() + 1 ) );
			StartEdit( ( int )g_hub.people.size() - 1, "" );
			return;
		case HIT_PNAME: if ( g_editPerson != h.arg ) StartEdit( h.arg, g_hub.people[ h.arg ].name ); return;
		case HIT_PDEL: g_hub.RemovePerson( h.arg ); return;
		case HIT_PLINK:
		{
			std::vector<std::string> opts( 1, "" );
			for ( auto &nm : g_hub.knownProfiles[ h.pad ] ) opts.push_back( nm );
			const Person &p = g_hub.people[ h.arg ];
			auto it = p.profiles.find( h.pad );
			int cur = 0;
			if ( it != p.profiles.end() )
				for ( size_t k = 1; k < opts.size(); ++k ) if ( _stricmp( opts[ k ].c_str(), it->second.c_str() ) == 0 ) cur = ( int )k;
			int next = ( cur + h.arg2 + ( int )opts.size() ) % ( int )opts.size();
			g_hub.LinkProfile( h.arg, h.pad, opts[ next ] );
			return;
		}
		default: break;
		}
		Pad *p = FindPad( h.pad );
		if ( !p ) return;
		switch ( h.kind )
		{
		case HIT_RUMBLE: g_hub.Rumble( *p ); break;
		default: break;
		}
		return;
	}
	CommitEdit();   // clicked nothing: finish typing a name
}

// ---------------------------------------------------------------------------
// Window anchoring
// ---------------------------------------------------------------------------
static BOOL CALLBACK FindSdlWindow( HWND h, LPARAM lp )
{
	wchar_t cls[ 32 ] = {};
	GetClassNameW( h, cls, 32 );
	if ( wcscmp( cls, L"SDL_app" ) ) return TRUE;
	wchar_t title[ 64 ] = {};
	GetWindowTextW( h, title, 64 );
	if ( wcscmp( title, L"Pad Hub" ) ) return TRUE;   // not the Settings window
	*( HWND * )lp = h;
	return FALSE;
}

static HWND HubHwnd()
{
	static HWND cached = nullptr;
	if ( cached && IsWindow( cached ) ) return cached;
	HWND h = nullptr;
	EnumThreadWindows( GetCurrentThreadId(), FindSdlWindow, ( LPARAM )&h );
	return cached = h;
}

// Monitor scaling for the hub window (1.0 at 100%, 1.5 at 150%...)
static float DpiScale()
{
	typedef UINT ( WINAPI *GetDpiForWindow_fn )( HWND );
	static GetDpiForWindow_fn fn = ( GetDpiForWindow_fn )GetProcAddress( GetModuleHandleW( L"user32.dll" ), "GetDpiForWindow" );
	HWND h = g_dpiHwnd ? g_dpiHwnd : HubHwnd();
	UINT dpi = fn && h ? fn( h ) : 0;
	return dpi ? dpi / 96.0f : 1.0f;
}

// Frame size around a client area, at the window's DPI
static void FrameSize( HWND h, int *fw, int *fh )
{
	typedef BOOL ( WINAPI *AdjustForDpi_fn )( RECT *, DWORD, BOOL, DWORD, UINT );
	static AdjustForDpi_fn fn = ( AdjustForDpi_fn )GetProcAddress( GetModuleHandleW( L"user32.dll" ), "AdjustWindowRectExForDpi" );
	RECT r = { 0, 0, 100, 100 };
	DWORD style = ( DWORD )GetWindowLongW( h, GWL_STYLE ), ex = ( DWORD )GetWindowLongW( h, GWL_EXSTYLE );
	if ( fn ) fn( &r, style, FALSE, ex, ( UINT )lroundf( DpiScale() * 96 ) );
	else AdjustWindowRectEx( &r, style, FALSE, ex );
	*fw = ( r.right - r.left ) - 100;
	*fh = ( r.bottom - r.top ) - 100;
}

static void SetUiScale( float s ) { g_uiScale = s; }

// A free (not anchored) window: 1320x760 at 100%, scaled for the monitor, centred
static void PlaceFree( HWND h, const RECT &work )
{
	float dpi = DpiScale();
	int workW = work.right - work.left, workH = work.bottom - work.top;
	int fw, fh;
	FrameSize( h, &fw, &fh );
	SDL_SetWindowMinimumSize( g_window, ( int )( 470 * dpi ), ( int )( 420 * dpi ) );
	int ow = std::min( ( int )( 1320 * dpi ) + fw, workW ), oh = std::min( ( int )( 760 * dpi ) + fh, workH );
	SetWindowPos( h, nullptr, work.left + ( workW - ow ) / 2, work.top + ( workH - oh ) / 2, ow, oh, SWP_NOZORDER | SWP_NOACTIVATE );
}

// Sizes and places the window for the anchor chosen on the Settings page.
// Called when the anchor changes, when a pad comes or goes, and when the window is shown.
static void ToggleFullscreen()
{
	g_fullscreen = !g_fullscreen;
	SDL_SetWindowFullscreen( g_window, g_fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0 );
	g_scroll = 0;
	if ( !g_fullscreen ) ApplyAnchor();   // back to its corner/edge or maximised
}

static void ApplyAnchor( bool startup )
{
	if ( g_fullscreen ) return;   // full screen covers everything; re-anchored when it ends
	HWND h = HubHwnd();
	std::string key = g_hub.Setting( "anchor", "none" );
	int a = kAnchorNone;
	for ( int i = 0; i < 9; ++i ) if ( key == kAnchors[ i ].key ) a = i;

	MONITORINFO mi = {};
	mi.cbSize = sizeof( mi );
	HMONITOR mon = h ? PreferredMonitor() : nullptr;
	bool moveMonitor = mon && mon != MonitorFromWindow( h, MONITOR_DEFAULTTOPRIMARY );
	if ( !mon && h ) mon = MonitorFromWindow( h, MONITOR_DEFAULTTOPRIMARY );
	if ( !h || !GetMonitorInfoW( mon, &mi ) ) return;
	RECT work = mi.rcWork;
	int workW = work.right - work.left, workH = work.bottom - work.top;
	if ( moveMonitor )
	{
		// over to the preferred display first (maximised windows must be restored to move)
		if ( IsZoomed( h ) ) ShowWindow( h, SW_RESTORE );
		RECT wr;
		GetWindowRect( h, &wr );
		int w = std::min< int >( wr.right - wr.left, workW ), hh = std::min< int >( wr.bottom - wr.top, workH );
		SetWindowPos( h, nullptr, work.left + ( workW - w ) / 2, work.top + ( workH - hh ) / 2, w, hh, SWP_NOZORDER | SWP_NOACTIVATE );
		startup = true;   // place it afresh there
	}

	const AnchorDef &ad = kAnchors[ a ];
	if ( g_uiMode == UI_FULL )
	{
		// Full: the window fills the screen; the anchor picks the edge the pads strip sits on
		g_wasFull = true;
		g_layout = LAYOUT_GRID;
		SetUiScale( 1.0f );
		g_stripSide = ad.row == 0 ? 0 : ad.row == 2 ? 1 : ad.col == 0 ? 2 : ad.col == 2 ? 3 : 0;   // Free: top
		g_stripAlign = ad.row == 1 ? 0 : ad.col;
		SDL_SetWindowMinimumSize( g_window, 100, 100 );
		// Maximising also activates a window, so it's only done while Pad Hub is in front;
		// otherwise (e.g. a pad connecting mid-game) the window is sized without taking focus.
		if ( IsWindowVisible( h ) && !IsZoomed( h ) && GetForegroundWindow() == h ) ShowWindow( h, SW_MAXIMIZE );
		else if ( !IsZoomed( h ) ) SetWindowPos( h, nullptr, work.left, work.top, workW, workH, SWP_NOZORDER | SWP_NOACTIVATE );
		g_scroll = 0;
		return;
	}
	bool leavingFull = g_wasFull;
	g_wasFull = false;
	if ( leavingFull && IsZoomed( h ) ) ShowWindow( h, IsWindowVisible( h ) ? SW_SHOWNOACTIVATE : SW_RESTORE );   // restore without taking focus

	if ( a == kAnchorNone )
	{
		if ( g_layout == LAYOUT_GRID && !startup && !leavingFull ) return;
		// a normal free window
		g_layout = LAYOUT_GRID;
		SetUiScale( 1.0f );
		PlaceFree( h, work );
		g_scroll = 0;
		return;
	}

	if ( IsWindowVisible( h ) && IsZoomed( h ) ) ShowWindow( h, SW_SHOWNOACTIVATE );   // restore without taking focus
	int fw, fh;
	FrameSize( h, &fw, &fh );
	int availW = workW - fw, availH = workH - fh;

	// window pixels per layout unit at 100% fit
	float dpi = DpiScale();
	int n = std::max( 1, ( int )g_hub.pads.size() );
	int rowW = ( int )( std::max( kMinW, kGap + n * ( kCardW + kGap ) ) * dpi ), rowH = ( int )( ( kHeaderH + kCardH + 2 * kGap ) * dpi );
	int colW = ( int )( std::max( kMinW, kCardW + 2 * kGap ) * dpi ), colH = ( int )( ( kHeaderH + kGap + n * ( kCardH + kGap ) ) * dpi );
	float rowS = std::min( { 1.0f, ( float )availW / rowW, ( float )availH / rowH } );
	float colS = std::min( { 1.0f, ( float )availH / colH, ( float )availW / colW } );
	const AnchorDef &d = kAnchors[ a ];
	bool row = d.row != 1 && ( d.col == 1 || rowS >= colS );   // top/bottom: row; sides: column; corners: bigger fit
	float s = std::clamp( row ? rowS : colS, kMinScale, 1.0f );
	int cw = std::min( availW, ( int )( ( row ? rowW : colW ) * s + 0.5f ) );
	int ch = std::min( availH, ( int )( ( row ? rowH : colH ) * s + 0.5f ) );
	g_layout = row ? LAYOUT_ROW : LAYOUT_COLUMN;
	SetUiScale( s );
	SDL_SetWindowMinimumSize( g_window, 100, 100 );
	g_scroll = 0;

	int ow = cw + fw, oh = ch + fh;
	int x = d.col == 0 ? work.left : d.col == 2 ? work.right - ow : work.left + ( workW - ow ) / 2;
	int y = d.row == 0 ? work.top : d.row == 2 ? work.bottom - oh : work.top + ( workH - oh ) / 2;
	SetWindowPos( h, nullptr, x, y, ow, oh, SWP_NOZORDER | SWP_NOACTIVATE );

	// Windows 10/11 frames have an invisible resize border; nudge it off-screen so the
	// visible edge meets the screen edge. (Skipped if the numbers look off, e.g. with DPI scaling.)
	RECT wr, vis;
	if ( GetWindowRect( h, &wr ) && SUCCEEDED( DwmGetWindowAttribute( h, DWMWA_EXTENDED_FRAME_BOUNDS, &vis, sizeof( vis ) ) ) )
	{
		int dl = vis.left - wr.left, dt = vis.top - wr.top, dr = wr.right - vis.right, db = wr.bottom - vis.bottom;
		auto ok = []( int v ) { return v >= 0 && v <= 16; };
		if ( ok( dl ) && ok( dt ) && ok( dr ) && ok( db ) )
		{
			int nx = x - ( d.col == 0 ? dl : d.col == 2 ? -dr : 0 );
			int ny = y - ( d.row == 0 ? dt : d.row == 2 ? -db : 0 );
			if ( nx != x || ny != y ) SetWindowPos( h, nullptr, nx, ny, ow, oh, SWP_NOZORDER | SWP_NOACTIVATE );
		}
	}
}

// ---------------------------------------------------------------------------
// Tray icon, single instance, start with Windows
// ---------------------------------------------------------------------------
static const wchar_t *kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

static bool StartupEnabled()
{
	HKEY k;
	if ( RegOpenKeyExW( HKEY_CURRENT_USER, kRunKey, 0, KEY_READ, &k ) != ERROR_SUCCESS ) return false;
	bool on = RegQueryValueExW( k, L"PadHub", nullptr, nullptr, nullptr, nullptr ) == ERROR_SUCCESS;
	RegCloseKey( k );
	return on;
}

static void SetStartup( bool on )
{
	HKEY k;
	if ( RegOpenKeyExW( HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &k ) != ERROR_SUCCESS ) return;
	if ( on )
	{
		wchar_t exe[ MAX_PATH ];
		GetModuleFileNameW( NULL, exe, MAX_PATH );
		std::wstring cmd = L"\"" + std::wstring( exe ) + L"\" --background";
		RegSetValueExW( k, L"PadHub", 0, REG_SZ, ( const BYTE * )cmd.c_str(), ( DWORD )( ( cmd.size() + 1 ) * sizeof( wchar_t ) ) );
	}
	else RegDeleteValueW( k, L"PadHub" );
	RegCloseKey( k );
}

static void AddTrayIcon()
{
	NOTIFYICONDATAW nid = {};
	nid.cbSize = sizeof( nid );
	nid.hWnd = g_msgWnd;
	nid.uID = 1;
	nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
	nid.uCallbackMessage = WM_TRAY;
	nid.hIcon = g_trayIcon ? g_trayIcon : LoadIcon( nullptr, IDI_APPLICATION );
	wcscpy_s( nid.szTip, L"Pad Hub" );
	Shell_NotifyIconW( NIM_ADD, &nid );
}

static void RemoveTrayIcon()
{
	NOTIFYICONDATAW nid = {};
	nid.cbSize = sizeof( nid );
	nid.hWnd = g_msgWnd;
	nid.uID = 1;
	Shell_NotifyIconW( NIM_DELETE, &nid );
}

static void UpdateTrayTip()
{
	NOTIFYICONDATAW nid = {};
	nid.cbSize = sizeof( nid );
	nid.hWnd = g_msgWnd;
	nid.uID = 1;
	nid.uFlags = NIF_TIP;
	_snwprintf_s( nid.szTip, _TRUNCATE, L"Pad Hub: %d controller%s, %d game%s", ( int )g_hub.pads.size(), g_hub.pads.size() == 1 ? L"" : L"s",
		( int )g_hub.AppNames().size(), g_hub.AppNames().size() == 1 ? L"" : L"s" );
	Shell_NotifyIconW( NIM_MODIFY, &nid );
}

static LRESULT CALLBACK MsgWndProc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
	if ( msg == WM_TRAY )
	{
		UINT ev = LOWORD( lp );
		if ( ev == WM_LBUTTONUP || ev == WM_LBUTTONDBLCLK ) g_wantShow = true;
		else if ( ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU )
		{
			HMENU m = CreatePopupMenu();
			AppendMenuW( m, MF_STRING, IDM_OPEN, L"Open Pad Hub" );
			AppendMenuW( m, MF_STRING, IDM_SETTINGS, L"Settings" );
			AppendMenuW( m, MF_SEPARATOR, 0, nullptr );
			AppendMenuW( m, MF_STRING | ( StartupEnabled() ? MF_CHECKED : 0 ), IDM_STARTUP, L"Start with Windows" );
			AppendMenuW( m, MF_STRING | ( g_hub.Setting( "keep_led", "1" ) == "1" ? MF_CHECKED : 0 ), IDM_KEEPLED, L"Keep light bar colours if a game resets them" );
			AppendMenuW( m, MF_SEPARATOR, 0, nullptr );
			AppendMenuW( m, MF_STRING, IDM_QUIT, L"Quit" );
			SetMenuDefaultItem( m, IDM_OPEN, FALSE );
			POINT pt;
			GetCursorPos( &pt );
			SetForegroundWindow( hwnd );
			int cmd = TrackPopupMenu( m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr );
			PostMessage( hwnd, WM_NULL, 0, 0 );
			DestroyMenu( m );
			if ( cmd == IDM_OPEN ) g_wantShow = true;
			else if ( cmd == IDM_SETTINGS ) g_wantSettings = true;
			else if ( cmd == IDM_STARTUP ) SetStartup( !StartupEnabled() );
			else if ( cmd == IDM_KEEPLED ) g_hub.SetSetting( "keep_led", g_hub.Setting( "keep_led", "1" ) == "1" ? "0" : "1" );
			else if ( cmd == IDM_QUIT ) g_running = false;
		}
		return 0;
	}
	if ( msg == WM_SHOWHUB ) { g_wantShow = true; return 0; }
	if ( msg == WM_QUITHUB ) { g_running = false; return 0; }
	if ( msg == WM_CLOSE ) { g_running = false; return 0; }   // e.g. taskkill or an installer: quit properly (pads off) instead of being killed
	if ( msg == WM_QUERYENDSESSION ) return TRUE;
	if ( msg == WM_ENDSESSION ) { if ( wp ) g_running = false; return 0; }
	if ( g_taskbarCreated && msg == g_taskbarCreated ) { AddTrayIcon(); return 0; }
	return DefWindowProcW( hwnd, msg, wp, lp );
}

static HICON MakeIcon( const Image &img )
{
	BITMAPV5HEADER bi = {};
	bi.bV5Size = sizeof( bi );
	bi.bV5Width = img.w;
	bi.bV5Height = -img.h;
	bi.bV5Planes = 1;
	bi.bV5BitCount = 32;
	bi.bV5Compression = BI_BITFIELDS;
	bi.bV5RedMask = 0x00FF0000; bi.bV5GreenMask = 0x0000FF00; bi.bV5BlueMask = 0x000000FF; bi.bV5AlphaMask = 0xFF000000;
	void *bits = nullptr;
	HDC dc = GetDC( nullptr );
	HBITMAP color = CreateDIBSection( dc, ( BITMAPINFO * )&bi, DIB_RGB_COLORS, &bits, nullptr, 0 );
	ReleaseDC( nullptr, dc );
	if ( !color ) return nullptr;
	memcpy( bits, img.px.data(), img.px.size() * 4 );
	HBITMAP mask = CreateBitmap( img.w, img.h, 1, 1, nullptr );
	ICONINFO ii = {};
	ii.fIcon = TRUE;
	ii.hbmColor = color;
	ii.hbmMask = mask;
	HICON icon = CreateIconIndirect( &ii );
	DeleteObject( color );
	DeleteObject( mask );
	return icon;
}

// ---------------------------------------------------------------------------
// Main
// ---------------------------------------------------------------------------
// Pad pictures, scaled from the PNGs straight to the size they are drawn at
static void LoadPics( float scale )
{
	g_picScale = scale;
	std::wstring assets = ExeDir() + L"assets\\";
	const wchar_t *files[ PIC_COUNT ] = { L"xbox360.png", L"ps4.png", L"ps5.png", L"xboxone.png" };
	int w = std::max( 1, ( int )lroundf( kImgW * scale ) ), h = std::max( 1, ( int )lroundf( kImgH * scale ) );
	for ( int i = 0; i < PIC_COUNT; ++i )
	{
		if ( g_pics[ i ] ) { SDL_DestroyTexture( g_pics[ i ] ); g_pics[ i ] = nullptr; }
		Image img;
		if ( LoadImageFile( assets + files[ i ], w, h, img ) ) g_pics[ i ] = MakeTexture( img.px.data(), img.w, img.h );
		else Log( "Missing picture %ls", files[ i ] );
	}
}

static void ShowHub()
{
	SDL_ShowWindow( g_window );
	SDL_RestoreWindow( g_window );
	ApplyAnchor();   // back to its corner/edge if it was moved
	SDL_RaiseWindow( g_window );
	HWND h = FindWindowW( L"SDL_app", L"Pad Hub" );
	if ( h ) SetForegroundWindow( h );
}

int WINAPI wWinMain( HINSTANCE inst, HINSTANCE, PWSTR, int )
{
	int argc = 0;
	wchar_t **argv = CommandLineToArgvW( GetCommandLineW(), &argc );
	bool background = false, demo = false, quit = false;
	std::wstring snapshot;
	for ( int i = 1; i < argc; ++i )
	{
		// --test-covers "name" [steamgriddb key]: log what each cover source finds, then exit
		if ( !wcscmp( argv[ i ], L"--test-covers" ) && i + 1 < argc )
		{
			if ( i + 2 < argc ) Library::SetSteamGridDbKey( Narrow( argv[ i + 2 ] ) );
			Library::TestCovers( Narrow( argv[ i + 1 ] ) );
			Library::Shutdown();
			return 0;
		}
		if ( !wcscmp( argv[ i ], L"--background" ) ) background = true;
		else if ( !wcscmp( argv[ i ], L"--quit" ) ) quit = true;
		else if ( !wcscmp( argv[ i ], L"--demo" ) ) demo = true;
		else if ( !wcscmp( argv[ i ], L"--people" ) ) g_tab = 1;
		else if ( !wcscmp( argv[ i ], L"--snapshot" ) && i + 1 < argc ) { snapshot = argv[ ++i ]; demo = true; }
	}

	// One hub per PC: a second launch just opens the first one's window.
	HANDLE mutex = nullptr;
	if ( snapshot.empty() )
	{
		mutex = CreateMutexW( nullptr, TRUE, L"Local\\PadHubSingleInstance" );
		if ( GetLastError() == ERROR_ALREADY_EXISTS )
		{
			HWND other = FindWindowW( kMsgClass, nullptr );
			if ( other && quit ) PostMessageW( other, WM_QUITHUB, 0, 0 );   // quit the running hub properly (pads off)
			else if ( other && !background ) PostMessageW( other, WM_SHOWHUB, 0, 0 );
			return 0;
		}
	}
	if ( quit ) return 0;   // nothing running to quit

	Log( "Pad Hub starting" );
	CoInitializeEx( nullptr, COINIT_APARTMENTTHREADED );
	CoCreateInstance( CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS( &g_wic ) );

	char err[ 256 ] = {};
	if ( !SDLDyn_Load( err, sizeof( err ) ) )
	{
		Log( "%s", err );
		MessageBoxA( nullptr, err, "Pad Hub", MB_ICONERROR );
		return 1;
	}
	Uint8 ver[ 3 ] = {};
	SDL_GetVersion( ver );
	Log( "SDL %d.%d.%d", ver[ 0 ], ver[ 1 ], ver[ 2 ] );

	SDL_SetHint( "SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1" ); // keep seeing pads while a game has focus
	SDL_SetHint( "SDL_JOYSTICK_HIDAPI_PS4_RUMBLE", "1" );       // needed for PS4 light bar over Bluetooth
	SDL_SetHint( "SDL_JOYSTICK_HIDAPI_PS5_RUMBLE", "1" );
	SDL_SetHint( "SDL_VIDEO_ALLOW_SCREENSAVER", "1" );
	SDL_SetHint( "SDL_QUIT_ON_LAST_WINDOW_CLOSE", "0" );
	SDL_SetHint( "SDL_RENDER_SCALE_QUALITY", "1" );
	SDL_SetHint( "SDL_WINDOWS_DPI_AWARENESS", "permonitorv2" );   // draw at the monitor's real resolution, not stretched by Windows
	if ( SDL_Init( SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER ) != 0 )
	{
		Log( "SDL_Init failed: %s", SDL_GetError() );
		MessageBoxA( nullptr, SDL_GetError(), "Pad Hub: SDL failed to start", MB_ICONERROR );
		return 1;
	}

	if ( snapshot.empty() && !g_hub.Init( err, sizeof( err ) ) )
	{
		MessageBoxA( nullptr, err, "Pad Hub", MB_ICONERROR );
		return 1;
	}

	g_window = SDL_CreateWindow( "Pad Hub", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1320, snapshot.empty() ? 760 : 1340,
		SDL_WINDOW_RESIZABLE | ( background ? SDL_WINDOW_HIDDEN : 0 ) );
	g_ren = g_window ? SDL_CreateRenderer( g_window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC ) : nullptr;
	if ( !g_ren && g_window ) g_ren = SDL_CreateRenderer( g_window, -1, 0 );
	if ( !g_ren )
	{
		Log( "Window/renderer failed: %s", SDL_GetError() );
		MessageBoxA( nullptr, SDL_GetError(), "Pad Hub: no window", MB_ICONERROR );
		return 1;
	}
	SDL_SetWindowMinimumSize( g_window, 470, 420 );

	// pictures
	std::wstring assets = ExeDir() + L"assets\\";
	LoadPics( DpiScale() );
	Image iconImg;
	if ( LoadImageFile( assets + L"ps5.png", 32, 24, iconImg ) )
	{
		// pad the 4:3 picture into a square icon
		Image sq;
		sq.w = sq.h = 32;
		sq.px.assign( 32 * 32, 0 );
		for ( int y = 0; y < 24; ++y )
			for ( int x = 0; x < 32; ++x ) sq.px[ ( y + 4 ) * 32 + x ] = iconImg.px[ y * 32 + x ];
		g_trayIcon = MakeIcon( sq );
		if ( SDL_CreateRGBSurfaceWithFormatFrom && SDL_SetWindowIcon && SDL_FreeSurface )
		{
			SDL_Surface *s = SDL_CreateRGBSurfaceWithFormatFrom( sq.px.data(), 32, 32, 32, 32 * 4, SDL_PIXELFORMAT_ARGB8888 );
			if ( s ) { SDL_SetWindowIcon( g_window, s ); SDL_FreeSurface( s ); }
		}
	}

	if ( demo ) g_hub.AddDemoPads();

	if ( !snapshot.empty() )
	{
		int w, h;
		SDL_GetRendererOutputSize( g_ren, &w, &h );
		for ( int i = 0; i < 2; ++i ) { SDL_Event e; while ( SDL_PollEvent( &e ) ) {} Draw( SDL_GetTicks() + 1000 ); }
		std::vector<uint32_t> px( ( size_t )w * h );
		SDL_RenderReadPixels( g_ren, nullptr, SDL_PIXELFORMAT_ARGB8888, px.data(), w * 4 );
		for ( auto &c : px ) c |= 0xFF000000;
		bool ok = SavePng( snapshot, px.data(), w, h );
		SDL_Quit();
		return ok ? 0 : 2;
	}

	// tray
	WNDCLASSW wc = {};
	wc.lpfnWndProc = MsgWndProc;
	wc.hInstance = inst;
	wc.lpszClassName = kMsgClass;
	RegisterClassW( &wc );
	g_msgWnd = CreateWindowExW( WS_EX_TOOLWINDOW, kMsgClass, L"Pad Hub", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr );
	g_taskbarCreated = RegisterWindowMessageW( L"TaskbarCreated" );
	AddTrayIcon();
	g_startTicks = SDL_GetTicks();
	Library::Load();
	Library::SetSteamGridDbKey( g_hub.Setting( "steamgriddb_key" ) );
	ApplyUiMode();
	ApplyAnchor( true );

	Uint32 lastDraw = 0, lastTip = 0;
	size_t lastPadCount = g_hub.pads.size();
	while ( g_running )
	{
		bool visible = ( SDL_GetWindowFlags( g_window ) & SDL_WINDOW_SHOWN ) && !( SDL_GetWindowFlags( g_window ) & SDL_WINDOW_HIDDEN );
		SDL_Event e;
		int got = SDL_WaitEventTimeout( &e, visible ? 15 : 40 );
		while ( got )
		{
			if ( SettingsEvent( e ) ) { got = SDL_PollEvent( &e ); continue; }
			switch ( e.type )
			{
			case SDL_WINDOWEVENT:
				if ( e.window.event == SDL_WINDOWEVENT_CLOSE ) SDL_HideWindow( g_window ); // keep running in the tray
				break;
			case SDL_MOUSEMOTION:
				// window pixels -> layout units (SDL only converts these when a logical size is set)
				g_mouseX = ( int )( e.motion.x / g_drawScale ); g_mouseY = ( int )( e.motion.y / g_drawScale );
				g_padNav = false;
				break;
			case SDL_MOUSEBUTTONDOWN:
			{
				int mx = ( int )( e.button.x / g_drawScale ), my = ( int )( e.button.y / g_drawScale );
				g_padNav = false;
				if ( e.button.button == SDL_BUTTON_LEFT ) OnMouseDown( mx, my );
				else if ( e.button.button == 3 && !PanelOpen() )   // right-click a game: its options
					for ( auto &h : g_hits )
						if ( h.kind == HIT_GLAUNCH && Inside( h.r, mx, my ) ) { g_menuGame = h.arg; break; }
				break;
			}
			case SDL_MOUSEWHEEL:
				if ( g_tab == 0 && g_layout == LAYOUT_ROW ) g_scroll += ( e.wheel.x - e.wheel.y ) * 60;   // the row scrolls sideways
				else if ( g_tab == 1 && ( e.wheel.x || g_mouseX >= g_peopleGamesX ) )   // Players: the players scroll sideways
					g_peopleScrollX = std::clamp( g_peopleScrollX + ( e.wheel.x - e.wheel.y ) * 60, 0, g_peopleScrollMax );
				else g_scroll -= e.wheel.y * 60;
				break;
			case SDL_CONTROLLERDEVICEADDED: g_hub.OnDeviceAdded( e.cdevice.which ); break;
			case SDL_CONTROLLERDEVICEREMOVED: g_hub.OnDeviceRemoved( e.cdevice.which ); break;
			case SDL_CONTROLLERBUTTONDOWN:
				g_hub.OnButton( e.cbutton.which );
				// pads drive the Full home page only while Pad Hub is the focused window
				JoinButton( e.cbutton.which, e.cbutton.button, ( SDL_GetWindowFlags( g_window ) & SDL_WINDOW_INPUT_FOCUS ) != 0 );
				break;
			case SDL_CONTROLLERAXISMOTION:
				if ( e.caxis.axis <= 1 )
				{
					// left stick acts as a d-pad: one move each time it's pushed past half way
					static std::map<int, std::pair<int, int>> held;
					int &last = e.caxis.axis == 0 ? held[ e.caxis.which ].first : held[ e.caxis.which ].second;
					int dir = e.caxis.value > 16000 ? 1 : e.caxis.value < -16000 ? -1 : 0;
					if ( dir && dir != last ) JoinButton( e.caxis.which, e.caxis.axis == 0 ? ( dir < 0 ? 13 : 14 ) : ( dir < 0 ? 11 : 12 ), ( SDL_GetWindowFlags( g_window ) & SDL_WINDOW_INPUT_FOCUS ) != 0 );
					last = dir;
				}
				break;
			case SDL_TEXTINPUT:
				if ( g_editPerson >= 0 && g_editText.size() < 40 ) g_editText += e.text.text;
				else if ( g_addStep == 3 ) TypeChar( e.text.text );
				break;
			case SDL_KEYDOWN:
				if ( g_addStep == 3 && ( e.key.sym == 0x40000050 || e.key.sym == 0x4000004F || e.key.sym == 0x4000004A || e.key.sym == 0x4000004D || e.key.sym == 127 ) )
				{
					// typing: Left / Right / Home / End move the text cursor, Delete removes after it
					if ( e.key.sym == 0x40000050 ) CaretLeft();
					else if ( e.key.sym == 0x4000004F ) CaretRight();
					else if ( e.key.sym == 0x4000004A ) g_typeCaret = 0;
					else if ( e.key.sym == 0x4000004D ) g_typeCaret = g_typeText.size();
					else TypeDelete();
					break;
				}
				if ( JoinActive() && ( e.key.sym >= 0x4000004F && e.key.sym <= 0x40000052 ) )
				{
					// arrow keys move around like the d-pad (on-screen keyboard, panels, library)
					static const int dpad[ 4 ] = { 14, 13, 12, 11 };   // right, left, down, up
					PadButton( dpad[ e.key.sym - 0x4000004F ] );
					break;
				}
				if ( JoinActive() && g_padNav && ( e.key.sym == 13 || e.key.sym == 0x40000058 ) && FocusIndex() >= 0 ) { ActivateFocus(); break; }   // Enter presses the highlighted key
				if ( e.key.sym == 0x40000044 ) ToggleFullscreen();   // F11
				else if ( g_addStep == 3 )   // typing a name or search
				{
					if ( e.key.sym == 8 ) TypeBackspace();
					else if ( e.key.sym == 'v' && ( e.key.mod & 0x00C0 ) ) { std::string c = ClipboardText(); for ( char ch : c ) if ( ch >= 32 || ch < 0 ) TypeChar( std::string( 1, ch ) ); }
					else if ( e.key.sym == 13 || e.key.sym == 0x40000058 ) FinishTyping();
					else if ( e.key.sym == 27 ) TypeBack();
				}
				else if ( e.key.sym == 27 && g_addStep ) CloseAdd();   // Esc closes the add-game picker
				else if ( e.key.sym == 27 && g_menuGame >= 0 ) g_menuGame = -1;
				else if ( e.key.sym == 27 && g_coverGame >= 0 ) g_coverGame = -1;
				else if ( e.key.sym == 27 && g_ghPanel ) g_ghPanel = false;
				else if ( e.key.sym == 27 && g_addMenu ) g_addMenu = false;
				else if ( e.key.sym == 27 && g_fullscreen && g_editPerson < 0 ) ToggleFullscreen();   // Esc leaves full screen
				if ( g_editPerson >= 0 )
				{
					if ( e.key.sym == 8 && !g_editText.empty() )   // backspace: one UTF-8 character
					{
						do g_editText.pop_back(); while ( !g_editText.empty() && ( g_editText.back() & 0xC0 ) == 0x80 );
					}
					else if ( e.key.sym == 13 || e.key.sym == 0x40000058 ) CommitEdit();   // Enter / keypad Enter
					else if ( e.key.sym == 27 ) { g_editText.clear(); CommitEdit(); }  // Esc: keep the old name
				}
				break;
			case SDL_QUIT: break; // only the tray's Quit ends the hub
			}
			got = SDL_PollEvent( &e );
		}

		Uint32 now = SDL_GetTicks();
		g_hub.Tick( now );
		TidyJoins();   // new pads pick their player
		Library::Poll();   // lookups that finished in the background
		if ( g_wantSettings ) { g_wantSettings = false; OpenSettings(); }
		PollInstall();
		if ( Update::GetState() == Update::READY && g_running )
		{
			// the new version is unpacked: hand over to the installer script and quit properly
			if ( Update::Restart() ) g_running = false;
		}
		if ( g_hub.pads.size() != lastPadCount ) { lastPadCount = g_hub.pads.size(); ApplyAnchor(); }   // resize the row/column
		if ( g_wantShow ) { g_wantShow = false; ShowHub(); visible = true; }
		if ( now - lastTip > 2000 )
		{
			lastTip = now;
			UpdateTrayTip();
			static int monitors = GetSystemMetrics( SM_CMONITORS );
			int m = GetSystemMetrics( SM_CMONITORS );
			if ( m != monitors ) { monitors = m; ApplyAnchor( true ); }   // a display came or went: the preferred one may differ
		}
		if ( visible && now - lastDraw >= 16 )
		{
			lastDraw = now;
			Draw( now );
			SDL_RenderPresent( g_ren );
		}
		if ( g_set.win && now - g_lastSettingsDraw >= 16 ) { g_lastSettingsDraw = now; DrawSettingsWindow(); }
	}
	CloseSettings();

	Log( "Pad Hub quitting" );
	RemoveTrayIcon();
	if ( g_hub.Setting( "pads_off_on_exit", "1" ) == "1" ) g_hub.TurnPadsOff();
	g_hub.Shutdown();
	Library::Shutdown();
	for ( auto &kv : g_text ) SDL_DestroyTexture( kv.second.tex );
	SDL_DestroyRenderer( g_ren );
	SDL_DestroyWindow( g_window );
	SDL_Quit();
	if ( mutex ) CloseHandle( mutex );
	return 0;
}
