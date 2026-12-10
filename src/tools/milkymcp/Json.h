/*
 *  tools/milkymcp/Json.h
 *
 *  Copyright 2026 hngt
 *
 *  This file is part of Milkytracker.
 *
 *  Milkytracker is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  Milkytracker is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with Milkytracker.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

// Minimal JSON value with parser and serializer (C++11, no dependencies).
// Sufficient for MCP / JSON-RPC message handling.

#ifndef MILKYMCP_JSON_H
#define MILKYMCP_JSON_H

#include <string>
#include <vector>
#include <utility>
#include <stdexcept>

class Json
{
public:
	enum Type { Null, Bool, Number, String, Array, Object };

	typedef std::vector<Json> ArrayType;
	typedef std::vector<std::pair<std::string, Json> > ObjectType;

	Json() : t(Null), b(false), n(0) {}
	Json(std::nullptr_t) : t(Null), b(false), n(0) {}
	Json(bool v) : t(Bool), b(v), n(0) {}
	Json(int v) : t(Number), b(false), n(v) {}
	Json(unsigned v) : t(Number), b(false), n(v) {}
	Json(long v) : t(Number), b(false), n((double)v) {}
	Json(long long v) : t(Number), b(false), n((double)v) {}
	Json(double v) : t(Number), b(false), n(v) {}
	Json(const char* v) : t(String), b(false), n(0), s(v ? v : "") {}
	Json(const std::string& v) : t(String), b(false), n(0), s(v) {}

	static Json array() { Json j; j.t = Array; return j; }
	static Json object() { Json j; j.t = Object; return j; }

	Type type() const { return t; }
	bool isNull() const { return t == Null; }
	bool isBool() const { return t == Bool; }
	bool isNumber() const { return t == Number; }
	bool isString() const { return t == String; }
	bool isArray() const { return t == Array; }
	bool isObject() const { return t == Object; }

	bool asBool() const { return b; }
	double asNumber() const { return n; }
	int asInt() const { return (int)n; }
	const std::string& asString() const { return s; }
	const ArrayType& items() const { return a; }
	const ObjectType& members() const { return o; }
	size_t size() const { return t == Array ? a.size() : (t == Object ? o.size() : 0); }

	// array access
	void push_back(const Json& v) { if (t != Array) { t = Array; a.clear(); } a.push_back(v); }
	const Json& operator[](size_t i) const { return a.at(i); }

	// object access (inserts on write)
	Json& operator[](const std::string& key);
	Json& operator[](const char* key) { return (*this)[std::string(key)]; }
	const Json* find(const std::string& key) const;
	bool has(const std::string& key) const { const Json* v = find(key); return v && !v->isNull(); }

	std::string dump() const;

	// throws std::runtime_error on malformed input
	static Json parse(const std::string& text);

private:
	Type t;
	bool b;
	double n;
	std::string s;
	ArrayType a;
	ObjectType o;

	void dumpTo(std::string& out) const;
	static void dumpString(const std::string& str, std::string& out);
};

#endif
