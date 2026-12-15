// Tiny JSON value, parser and writer: enough for the hub's line-based protocol.
#pragma once
#include <string>
#include <vector>
#include <utility>

struct Json
{
	enum Type { Null, Bool, Num, Str, Arr, Obj };
	Type t = Null;
	bool b = false;
	double n = 0;
	std::string s;
	std::vector<Json> a;
	std::vector<std::pair<std::string, Json>> o;

	Json() {}
	Json( bool v ) : t( Bool ), b( v ) {}
	Json( int v ) : t( Num ), n( v ) {}
	Json( double v ) : t( Num ), n( v ) {}
	Json( const char *v ) : t( Str ), s( v ? v : "" ) {}
	Json( const std::string &v ) : t( Str ), s( v ) {}

	static Json array() { Json j; j.t = Arr; return j; }
	static Json object() { Json j; j.t = Obj; return j; }

	bool isNull() const { return t == Null; }
	bool isNum() const { return t == Num; }
	bool isStr() const { return t == Str; }
	bool isArr() const { return t == Arr; }
	bool isObj() const { return t == Obj; }

	const Json *get( const char *key ) const;
	Json &set( const std::string &key, const Json &v );
	Json &push( const Json &v ) { t = Arr; a.push_back( v ); return a.back(); }

	std::string str( const char *key, const char *def = "" ) const;
	double num( const char *key, double def = 0 ) const;
	bool has( const char *key ) const { const Json *j = get( key ); return j && !j->isNull(); }

	std::string dump() const;
	static Json parse( const std::string &text, bool *ok );
	bool operator==( const Json &other ) const { return dump() == other.dump(); }
	bool operator!=( const Json &other ) const { return !( *this == other ); }
};
