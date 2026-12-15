#include "json.h"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

const Json *Json::get( const char *key ) const
{
	if ( t != Obj ) return nullptr;
	for ( auto &kv : o )
		if ( kv.first == key ) return &kv.second;
	return nullptr;
}

Json &Json::set( const std::string &key, const Json &v )
{
	t = Obj;
	for ( auto &kv : o )
		if ( kv.first == key ) { kv.second = v; return kv.second; }
	o.emplace_back( key, v );
	return o.back().second;
}

std::string Json::str( const char *key, const char *def ) const
{
	const Json *j = get( key );
	if ( !j ) return def;
	if ( j->t == Str ) return j->s;
	if ( j->t == Num ) return j->dump();
	return def;
}

double Json::num( const char *key, double def ) const
{
	const Json *j = get( key );
	if ( !j ) return def;
	if ( j->t == Num ) return j->n;
	if ( j->t == Str && !j->s.empty() ) return atof( j->s.c_str() );
	if ( j->t == Bool ) return j->b ? 1 : 0;
	return def;
}

static void DumpString( std::string &out, const std::string &s )
{
	out += '"';
	for ( unsigned char c : s )
	{
		switch ( c )
		{
		case '"': out += "\\\""; break;
		case '\\': out += "\\\\"; break;
		case '\n': out += "\\n"; break;
		case '\r': out += "\\r"; break;
		case '\t': out += "\\t"; break;
		default:
			if ( c < 0x20 ) { char buf[ 8 ]; snprintf( buf, sizeof( buf ), "\\u%04x", c ); out += buf; }
			else out += ( char )c;
		}
	}
	out += '"';
}

static void Dump( std::string &out, const Json &j )
{
	switch ( j.t )
	{
	case Json::Null: out += "null"; break;
	case Json::Bool: out += j.b ? "true" : "false"; break;
	case Json::Num:
	{
		char buf[ 32 ];
		if ( !isfinite( j.n ) ) out += "0";
		else if ( j.n == floor( j.n ) && fabs( j.n ) < 1e15 ) { snprintf( buf, sizeof( buf ), "%.0f", j.n ); out += buf; }
		else { snprintf( buf, sizeof( buf ), "%.10g", j.n ); out += buf; }
		break;
	}
	case Json::Str: DumpString( out, j.s ); break;
	case Json::Arr:
		out += '[';
		for ( size_t i = 0; i < j.a.size(); ++i ) { if ( i ) out += ','; Dump( out, j.a[ i ] ); }
		out += ']';
		break;
	case Json::Obj:
		out += '{';
		for ( size_t i = 0; i < j.o.size(); ++i )
		{
			if ( i ) out += ',';
			DumpString( out, j.o[ i ].first );
			out += ':';
			Dump( out, j.o[ i ].second );
		}
		out += '}';
		break;
	}
}

std::string Json::dump() const
{
	std::string out;
	Dump( out, *this );
	return out;
}

namespace
{
	struct Parser
	{
		const char *p, *end;
		int depth = 0;
		bool ok = true;

		void ws() { while ( p < end && ( *p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' ) ) ++p; }
		bool lit( const char *w ) { size_t n = strlen( w ); if ( ( size_t )( end - p ) >= n && !strncmp( p, w, n ) ) { p += n; return true; } return false; }

		static void Utf8( std::string &out, unsigned cp )
		{
			if ( cp < 0x80 ) out += ( char )cp;
			else if ( cp < 0x800 ) { out += ( char )( 0xC0 | ( cp >> 6 ) ); out += ( char )( 0x80 | ( cp & 0x3F ) ); }
			else if ( cp < 0x10000 ) { out += ( char )( 0xE0 | ( cp >> 12 ) ); out += ( char )( 0x80 | ( ( cp >> 6 ) & 0x3F ) ); out += ( char )( 0x80 | ( cp & 0x3F ) ); }
			else { out += ( char )( 0xF0 | ( cp >> 18 ) ); out += ( char )( 0x80 | ( ( cp >> 12 ) & 0x3F ) ); out += ( char )( 0x80 | ( ( cp >> 6 ) & 0x3F ) ); out += ( char )( 0x80 | ( cp & 0x3F ) ); }
		}

		unsigned hex4()
		{
			if ( end - p < 4 ) { ok = false; return 0; }
			unsigned v = 0;
			for ( int i = 0; i < 4; ++i )
			{
				char c = *p++;
				v <<= 4;
				if ( c >= '0' && c <= '9' ) v |= c - '0';
				else if ( c >= 'a' && c <= 'f' ) v |= c - 'a' + 10;
				else if ( c >= 'A' && c <= 'F' ) v |= c - 'A' + 10;
				else { ok = false; return 0; }
			}
			return v;
		}

		bool string( std::string &out )
		{
			if ( p >= end || *p != '"' ) return false;
			++p;
			while ( p < end && *p != '"' )
			{
				char c = *p++;
				if ( c != '\\' ) { out += c; continue; }
				if ( p >= end ) return false;
				char e = *p++;
				switch ( e )
				{
				case 'n': out += '\n'; break;
				case 't': out += '\t'; break;
				case 'r': out += '\r'; break;
				case 'b': out += '\b'; break;
				case 'f': out += '\f'; break;
				case 'u':
				{
					unsigned cp = hex4();
					if ( cp >= 0xD800 && cp < 0xDC00 && end - p >= 6 && p[ 0 ] == '\\' && p[ 1 ] == 'u' )
					{
						p += 2;
						unsigned lo = hex4();
						cp = 0x10000 + ( ( cp - 0xD800 ) << 10 ) + ( lo - 0xDC00 );
					}
					Utf8( out, cp );
					break;
				}
				default: out += e;
				}
			}
			if ( p >= end ) return false;
			++p;
			return ok;
		}

		bool value( Json &j )
		{
			if ( ++depth > 64 ) return false;
			ws();
			if ( p >= end ) return false;
			bool r = true;
			char c = *p;
			if ( c == '{' )
			{
				++p; j = Json::object(); ws();
				if ( p < end && *p == '}' ) { ++p; }
				else for ( ;; )
				{
					ws();
					std::string k;
					if ( !string( k ) ) { r = false; break; }
					ws();
					if ( p >= end || *p != ':' ) { r = false; break; }
					++p;
					Json v;
					if ( !value( v ) ) { r = false; break; }
					j.set( k, v );
					ws();
					if ( p < end && *p == ',' ) { ++p; continue; }
					if ( p < end && *p == '}' ) { ++p; break; }
					r = false; break;
				}
			}
			else if ( c == '[' )
			{
				++p; j = Json::array(); ws();
				if ( p < end && *p == ']' ) { ++p; }
				else for ( ;; )
				{
					Json v;
					if ( !value( v ) ) { r = false; break; }
					j.a.push_back( v );
					ws();
					if ( p < end && *p == ',' ) { ++p; continue; }
					if ( p < end && *p == ']' ) { ++p; break; }
					r = false; break;
				}
			}
			else if ( c == '"' ) { j = Json( "" ); r = string( j.s ); }
			else if ( lit( "true" ) ) j = Json( true );
			else if ( lit( "false" ) ) j = Json( false );
			else if ( lit( "null" ) ) j = Json();
			else
			{
				char *e = nullptr;
				std::string tmp( p, ( size_t )( end - p < 64 ? end - p : 64 ) );
				double d = strtod( tmp.c_str(), &e );
				if ( e == tmp.c_str() ) r = false;
				else { p += e - tmp.c_str(); j = Json( d ); }
			}
			--depth;
			return r && ok;
		}
	};
}

Json Json::parse( const std::string &text, bool *ok )
{
	Parser ps;
	ps.p = text.data();
	ps.end = text.data() + text.size();
	Json j;
	bool r = ps.value( j );
	ps.ws();
	if ( ps.p != ps.end ) r = false;
	if ( ok ) *ok = r;
	return r ? j : Json();
}
