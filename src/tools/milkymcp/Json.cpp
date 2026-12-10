/*
 *  tools/milkymcp/Json.cpp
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

#include "Json.h"
#include <cstdio>
#include <cstdlib>
#include <cmath>

Json& Json::operator[](const std::string& key)
{
	if (t != Object)
	{
		t = Object;
		o.clear();
	}
	for (size_t i = 0; i < o.size(); i++)
		if (o[i].first == key)
			return o[i].second;
	o.push_back(std::make_pair(key, Json()));
	return o.back().second;
}

const Json* Json::find(const std::string& key) const
{
	if (t != Object)
		return NULL;
	for (size_t i = 0; i < o.size(); i++)
		if (o[i].first == key)
			return &o[i].second;
	return NULL;
}

void Json::dumpString(const std::string& str, std::string& out)
{
	out += '"';
	for (size_t i = 0; i < str.size(); i++)
	{
		unsigned char c = (unsigned char)str[i];
		switch (c)
		{
			case '"': out += "\\\""; break;
			case '\\': out += "\\\\"; break;
			case '\n': out += "\\n"; break;
			case '\r': out += "\\r"; break;
			case '\t': out += "\\t"; break;
			case '\b': out += "\\b"; break;
			case '\f': out += "\\f"; break;
			default:
				if (c < 0x20)
				{
					char buf[8];
					snprintf(buf, sizeof(buf), "\\u%04x", c);
					out += buf;
				}
				else
					out += (char)c;
		}
	}
	out += '"';
}

void Json::dumpTo(std::string& out) const
{
	switch (t)
	{
		case Null: out += "null"; break;
		case Bool: out += b ? "true" : "false"; break;
		case Number:
		{
			char buf[32];
			if (std::isfinite(n) && n == std::floor(n) && std::fabs(n) < 1e15)
				snprintf(buf, sizeof(buf), "%lld", (long long)n);
			else if (std::isfinite(n))
				snprintf(buf, sizeof(buf), "%.17g", n);
			else
				snprintf(buf, sizeof(buf), "null");
			out += buf;
			break;
		}
		case String: dumpString(s, out); break;
		case Array:
			out += '[';
			for (size_t i = 0; i < a.size(); i++)
			{
				if (i) out += ',';
				a[i].dumpTo(out);
			}
			out += ']';
			break;
		case Object:
			out += '{';
			for (size_t i = 0; i < o.size(); i++)
			{
				if (i) out += ',';
				dumpString(o[i].first, out);
				out += ':';
				o[i].second.dumpTo(out);
			}
			out += '}';
			break;
	}
}

std::string Json::dump() const
{
	std::string out;
	dumpTo(out);
	return out;
}

namespace
{
	struct Parser
	{
		const std::string& src;
		size_t pos;
		int depth;

		Parser(const std::string& s) : src(s), pos(0), depth(0) {}

		void fail(const char* msg)
		{
			char buf[128];
			snprintf(buf, sizeof(buf), "JSON parse error at offset %u: %s", (unsigned)pos, msg);
			throw std::runtime_error(buf);
		}

		void ws()
		{
			while (pos < src.size() && (src[pos] == ' ' || src[pos] == '\t' || src[pos] == '\n' || src[pos] == '\r'))
				pos++;
		}

		bool match(const char* lit)
		{
			size_t len = strlen_(lit);
			if (src.compare(pos, len, lit) == 0)
			{
				pos += len;
				return true;
			}
			return false;
		}

		static size_t strlen_(const char* s) { size_t l = 0; while (s[l]) l++; return l; }

		static void appendUtf8(std::string& out, unsigned cp)
		{
			if (cp < 0x80)
				out += (char)cp;
			else if (cp < 0x800)
			{
				out += (char)(0xC0 | (cp >> 6));
				out += (char)(0x80 | (cp & 0x3F));
			}
			else if (cp < 0x10000)
			{
				out += (char)(0xE0 | (cp >> 12));
				out += (char)(0x80 | ((cp >> 6) & 0x3F));
				out += (char)(0x80 | (cp & 0x3F));
			}
			else
			{
				out += (char)(0xF0 | (cp >> 18));
				out += (char)(0x80 | ((cp >> 12) & 0x3F));
				out += (char)(0x80 | ((cp >> 6) & 0x3F));
				out += (char)(0x80 | (cp & 0x3F));
			}
		}

		unsigned hex4()
		{
			if (pos + 4 > src.size())
				fail("truncated \\u escape");
			unsigned v = 0;
			for (int i = 0; i < 4; i++)
			{
				char c = src[pos++];
				v <<= 4;
				if (c >= '0' && c <= '9') v |= c - '0';
				else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
				else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
				else fail("bad \\u escape");
			}
			return v;
		}

		std::string str()
		{
			// assumes src[pos] == '"'
			pos++;
			std::string out;
			while (true)
			{
				if (pos >= src.size())
					fail("unterminated string");
				char c = src[pos++];
				if (c == '"')
					break;
				if (c != '\\')
				{
					out += c;
					continue;
				}
				if (pos >= src.size())
					fail("unterminated escape");
				char e = src[pos++];
				switch (e)
				{
					case '"': out += '"'; break;
					case '\\': out += '\\'; break;
					case '/': out += '/'; break;
					case 'b': out += '\b'; break;
					case 'f': out += '\f'; break;
					case 'n': out += '\n'; break;
					case 'r': out += '\r'; break;
					case 't': out += '\t'; break;
					case 'u':
					{
						unsigned cp = hex4();
						if (cp >= 0xD800 && cp <= 0xDBFF && pos + 6 <= src.size() &&
							src[pos] == '\\' && src[pos + 1] == 'u')
						{
							pos += 2;
							unsigned lo = hex4();
							if (lo >= 0xDC00 && lo <= 0xDFFF)
								cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
							else
							{
								appendUtf8(out, 0xFFFD);
								cp = lo;
							}
						}
						appendUtf8(out, cp);
						break;
					}
					default:
						fail("bad escape");
				}
			}
			return out;
		}

		Json value()
		{
			ws();
			if (pos >= src.size())
				fail("unexpected end of input");
			char c = src[pos];
			if (c == '{')
			{
				if (++depth > 256) fail("nesting too deep");
				pos++;
				Json obj = Json::object();
				ws();
				if (pos < src.size() && src[pos] == '}')
				{
					pos++;
					depth--;
					return obj;
				}
				while (true)
				{
					ws();
					if (pos >= src.size() || src[pos] != '"')
						fail("expected object key");
					std::string key = str();
					ws();
					if (pos >= src.size() || src[pos] != ':')
						fail("expected ':'");
					pos++;
					obj[key] = value();
					ws();
					if (pos < src.size() && src[pos] == ',') { pos++; continue; }
					if (pos < src.size() && src[pos] == '}') { pos++; break; }
					fail("expected ',' or '}'");
				}
				depth--;
				return obj;
			}
			if (c == '[')
			{
				if (++depth > 256) fail("nesting too deep");
				pos++;
				Json arr = Json::array();
				ws();
				if (pos < src.size() && src[pos] == ']')
				{
					pos++;
					depth--;
					return arr;
				}
				while (true)
				{
					arr.push_back(value());
					ws();
					if (pos < src.size() && src[pos] == ',') { pos++; continue; }
					if (pos < src.size() && src[pos] == ']') { pos++; break; }
					fail("expected ',' or ']'");
				}
				depth--;
				return arr;
			}
			if (c == '"')
				return Json(str());
			if (match("true")) return Json(true);
			if (match("false")) return Json(false);
			if (match("null")) return Json();
			if (c == '-' || (c >= '0' && c <= '9'))
			{
				size_t start = pos;
				if (src[pos] == '-') pos++;
				while (pos < src.size() && ((src[pos] >= '0' && src[pos] <= '9') || src[pos] == '.' ||
					   src[pos] == 'e' || src[pos] == 'E' || src[pos] == '+' || src[pos] == '-'))
					pos++;
				std::string num = src.substr(start, pos - start);
				char* end = NULL;
				double d = strtod(num.c_str(), &end);
				if (end == num.c_str() || *end != 0)
					fail("bad number");
				return Json(d);
			}
			fail("unexpected character");
			return Json();
		}
	};
}

Json Json::parse(const std::string& text)
{
	Parser p(text);
	Json v = p.value();
	p.ws();
	if (p.pos != text.size())
		p.fail("trailing characters");
	return v;
}
