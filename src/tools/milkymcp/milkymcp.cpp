/*
 *  tools/milkymcp/milkymcp.cpp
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

// milkymcp - Model Context Protocol server for MilkyTracker songs.
//
// Speaks MCP (JSON-RPC 2.0, newline delimited) over stdin/stdout and lets an
// MCP client create, inspect, edit, save and render .XM/.MOD modules headlessly,
// using the same replay and file format code as MilkyTracker itself.

#include "Json.h"
#include "SongModel.h"
#include "XModule.h"
#include "version.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>
#include <functional>
#include <stdexcept>
#include <sstream>
#include <algorithm>

#ifdef _WIN32
#include <io.h>
#include <fcntl.h>
#define dup _dup
#define dup2 _dup2
#define fdopen _fdopen
#define fileno _fileno
#else
#include <unistd.h>
#endif

namespace
{

const char* const kServerName = "milkytracker";
const char* const kDefaultProtocol = "2025-06-18";
const char* const kSupportedProtocols[] = { "2025-06-18", "2025-03-26", "2024-11-05" };

FILE* protocolOut = stdout;

void send(const Json& msg)
{
	std::string line = msg.dump();
	line += '\n';
	fwrite(line.data(), 1, line.size(), protocolOut);
	fflush(protocolOut);
}

// --- argument helpers ------------------------------------------------------

struct ToolError : std::runtime_error
{
	ToolError(const std::string& m) : std::runtime_error(m) {}
};

const Json* arg(const Json& args, const char* name)
{
	const Json* v = args.find(name);
	return (v && !v->isNull()) ? v : NULL;
}

int intArg(const Json& args, const char* name, int def, bool required = false)
{
	const Json* v = arg(args, name);
	if (!v)
	{
		if (required)
			throw ToolError(std::string("missing required argument '") + name + "'");
		return def;
	}
	if (v->isNumber())
		return v->asInt();
	if (v->isString())
	{
		char* end = NULL;
		long l = strtol(v->asString().c_str(), &end, 0);
		if (end && *end == 0 && !v->asString().empty())
			return (int)l;
	}
	throw ToolError(std::string("argument '") + name + "' must be an integer");
}

std::string strArg(const Json& args, const char* name, const std::string& def, bool required = false)
{
	const Json* v = arg(args, name);
	if (!v)
	{
		if (required)
			throw ToolError(std::string("missing required argument '") + name + "'");
		return def;
	}
	if (!v->isString())
		throw ToolError(std::string("argument '") + name + "' must be a string");
	return v->asString();
}

bool boolArg(const Json& args, const char* name, bool def)
{
	const Json* v = arg(args, name);
	if (!v)
		return def;
	if (!v->isBool())
		throw ToolError(std::string("argument '") + name + "' must be a boolean");
	return v->asBool();
}

// --- schema helpers --------------------------------------------------------

Json prop(const char* type, const char* description)
{
	Json p = Json::object();
	p["type"] = type;
	p["description"] = description;
	return p;
}

Json intProp(const char* description, int minimum, int maximum)
{
	Json p = prop("integer", description);
	p["minimum"] = minimum;
	p["maximum"] = maximum;
	return p;
}

Json schema(const Json& properties, const std::vector<std::string>& required = std::vector<std::string>())
{
	Json s = Json::object();
	s["type"] = "object";
	s["properties"] = properties.isObject() ? properties : Json::object();
	if (!required.empty())
	{
		Json r = Json::array();
		for (size_t i = 0; i < required.size(); i++)
			r.push_back(required[i]);
		s["required"] = r;
	}
	s["additionalProperties"] = false;
	return s;
}

// --- results ---------------------------------------------------------------

Json textResult(const std::string& text, bool isError = false)
{
	Json content = Json::object();
	content["type"] = "text";
	content["text"] = text;
	Json result = Json::object();
	Json arr = Json::array();
	arr.push_back(content);
	result["content"] = arr;
	if (isError)
		result["isError"] = true;
	return result;
}

Json jsonResult(const Json& data)
{
	Json result = textResult(data.dump());
	if (data.isObject())
		result["structuredContent"] = data;
	return result;
}

// --- reference text --------------------------------------------------------

const char* const kEffectsReference =
"# MilkyTracker / FastTracker II pattern reference\n"
"\n"
"## Cell text format\n"
"`NOTE INS VOL EFF`, e.g. `C-4 01 40 A0F`. Empty fields: `---`, `..`, `..`, `...`.\n"
"- NOTE: `C-4`, `C#4`, `Db4` (flats accepted), octaves 0-7; `===` or `OFF` = key off; `---` = none.\n"
"- INS: instrument number in hex `01`-`80`; `..` = none (keeps the channel's current instrument).\n"
"- VOL (volume column): `00`-`40` hex = set volume; or a symbol plus one hex digit:\n"
"  `-x` slide down, `+x` slide up, `dx` fine slide down, `ux` fine slide up, `sx` vibrato speed,\n"
"  `vx` vibrato depth, `px` set panning, `lx` pan slide left, `rx` pan slide right, `mx` tone portamento.\n"
"- EFF: effect letter plus two hex digits (`xy`):\n"
"\n"
"| Eff | Meaning | | Eff | Meaning |\n"
"|---|---|---|---|---|\n"
"| 0xy | Arpeggio (note, +x, +y semitones) | | Bxx | Position jump to order xx |\n"
"| 1xx | Portamento up | | Cxx | Set volume (00-40) |\n"
"| 2xx | Portamento down | | Dxx | Pattern break, next order at row xx (decimal digits) |\n"
"| 3xx | Tone portamento (slide to note) | | E.. | Extended, see below |\n"
"| 4xy | Vibrato (speed x, depth y) | | Fxx | Set speed (01-1F ticks/row) or BPM (20-FF) |\n"
"| 5xy | Tone porta + volume slide | | Gxx | Set global volume (00-40) |\n"
"| 6xy | Vibrato + volume slide | | Hxy | Global volume slide |\n"
"| 7xy | Tremolo | | Kxx | Key off after xx ticks |\n"
"| 8xx | Set panning (00 left - FF right) | | Lxx | Set envelope position |\n"
"| 9xx | Sample offset (xx * 256) | | Pxy | Panning slide |\n"
"| Axy | Volume slide (x up / y down) | | Rxy | Multi retrig note |\n"
"|     |  | | Txy | Tremor |\n"
"|     |  | | X1x/X2x | Extra fine porta up/down |\n"
"\n"
"Extended effects: E1x fine porta up, E2x fine porta down, E3x glissando control, E4x vibrato waveform,\n"
"E5x set finetune, E6x pattern loop (E60 set start, E6x loop x times), E7x tremolo waveform, E8x set panning (coarse),\n"
"E9x retrigger every x ticks, EAx fine volume slide up, EBx fine volume slide down, ECx note cut after x ticks,\n"
"EDx note delay x ticks, EEx pattern delay x rows.\n"
"\n"
"## Timing\n"
"Speed = ticks per row (default 6), BPM default 125. At speed 6 / 125 BPM one row lasts 0.12 s\n"
"(row seconds = speed * 2.5 / BPM). Four rows per beat is the usual convention.\n"
"\n"
"## Numbering\n"
"Patterns, orders, rows and channels are 0-based (decimal in tool arguments). Instruments are 1-based;\n"
"in pattern text they are hex (`0A` = instrument 10). Samples within an instrument are 0-15.\n";

// --- the server ------------------------------------------------------------

struct Tool
{
	std::string name;
	std::string description;
	Json inputSchema;
	std::function<Json(const Json&)> handler;
	bool readOnly;
};

class Server
{
public:
	Server();
	void run();

private:
	SongModel song;
	std::vector<Tool> tools;
	bool initialized;

	void registerTools();
	void add(const char* name, const char* description, const Json& inputSchema, bool readOnly,
			 std::function<Json(const Json&)> handler);

	void handle(const Json& msg);
	Json dispatch(const std::string& method, const Json& params);
	Json callTool(const Json& params);
	Json listResources();
	Json readResource(const Json& params);

	Json songInfo();
	Json sampleJson(const SampleInfo& s);
	std::string patternText(int pattern, int rowStart, int rowEnd, int chStart, int chEnd);
	int writePatternText(int pattern, const std::string& text, int rowStart, int chStart);
	int writePatternCells(int pattern, const Json& cells);
};

Server::Server() : initialized(false)
{
	registerTools();
}

void Server::add(const char* name, const char* description, const Json& inputSchema, bool readOnly,
				 std::function<Json(const Json&)> handler)
{
	Tool t;
	t.name = name;
	t.description = description;
	t.inputSchema = inputSchema;
	t.handler = handler;
	t.readOnly = readOnly;
	tools.push_back(t);
}

Json Server::sampleJson(const SampleInfo& s)
{
	Json j = Json::object();
	j["sample"] = s.index;
	j["name"] = s.name;
	j["length"] = (double)s.length;
	j["bits"] = s.bits;
	j["loop"] = s.loop;
	if (s.loop != "none")
	{
		j["loop_start"] = (double)s.loopStart;
		j["loop_length"] = (double)s.loopLength;
	}
	j["volume"] = s.volume;
	j["panning"] = s.panning;
	j["finetune"] = s.finetune;
	j["relative_note"] = s.relativeNote;
	return j;
}

Json Server::songInfo()
{
	Json info = Json::object();
	info["path"] = song.getPath().empty() ? Json() : Json(song.getPath());
	info["modified"] = song.isModified();
	info["loaded_format"] = song.getOriginalFormat();
	info["title"] = song.getTitle();
	info["channels"] = song.getChannels();
	info["bpm"] = song.getBPM();
	info["speed"] = song.getSpeed();
	info["main_volume"] = song.getMainVolume();
	info["linear_frequencies"] = song.usesLinearFrequencies();
	info["restart"] = song.getRestart();

	Json orders = Json::array();
	std::vector<int> ord = song.getOrders();
	for (size_t i = 0; i < ord.size(); i++)
		orders.push_back(ord[i]);
	info["orders"] = orders;

	Json patterns = Json::array();
	for (int p = 0; p < song.getNumPatterns(); p++)
	{
		Json pj = Json::object();
		pj["pattern"] = p;
		pj["rows"] = song.getPatternRows(p);
		patterns.push_back(pj);
	}
	info["patterns"] = patterns;

	Json instruments = Json::array();
	for (int i = 1; i <= song.getNumInstruments(); i++)
	{
		if (!song.instrumentIsUsed(i))
			continue;
		InstrumentInfo ins = song.getInstrument(i);
		Json ij = Json::object();
		ij["instrument"] = i;
		ij["name"] = ins.name;
		ij["samples"] = (int)ins.samples.size();
		instruments.push_back(ij);
	}
	info["instruments"] = instruments;
	info["estimated_length_seconds"] = song.estimateLengthSeconds();
	return info;
}

std::string Server::patternText(int pattern, int rowStart, int rowEnd, int chStart, int chEnd)
{
	int rows = song.getPatternRows(pattern);
	int channels = song.getChannels();
	if (rowEnd < 0 || rowEnd >= rows) rowEnd = rows - 1;
	if (chEnd < 0 || chEnd >= channels) chEnd = channels - 1;
	if (rowStart < 0 || rowStart > rowEnd)
		throw ToolError("invalid row range");
	if (chStart < 0 || chStart > chEnd)
		throw ToolError("invalid channel range");

	std::ostringstream out;
	out << "Pattern " << pattern << " (" << rows << " rows), rows " << rowStart << "-" << rowEnd
		<< ", channels " << chStart << "-" << chEnd << "\n";
	out << "Row";
	for (int c = chStart; c <= chEnd; c++)
	{
		char buf[32];
		snprintf(buf, sizeof(buf), " | Ch%-11d", c);
		out << buf;
	}
	out << " |\n";
	for (int r = rowStart; r <= rowEnd; r++)
	{
		char buf[16];
		snprintf(buf, sizeof(buf), "%03d", r);
		out << buf;
		for (int c = chStart; c <= chEnd; c++)
			out << " | " << CellText::formatCell(song.getCell(pattern, r, c));
		out << " |\n";
	}
	return out.str();
}

namespace
{
	std::string trim(const std::string& s)
	{
		size_t a = s.find_first_not_of(" \t\r");
		if (a == std::string::npos)
			return "";
		size_t b = s.find_last_not_of(" \t\r");
		return s.substr(a, b - a + 1);
	}

	bool isAllDigits(const std::string& s)
	{
		if (s.empty())
			return false;
		for (size_t i = 0; i < s.size(); i++)
			if (s[i] < '0' || s[i] > '9')
				return false;
		return true;
	}

	struct PendingCell
	{
		int row, channel;
		Cell cell;
	};
}

// Parses text in the same layout pattern_get produces. Validates everything
// before writing anything, so a syntax error leaves the pattern untouched.
int Server::writePatternText(int pattern, const std::string& text, int rowStart, int chStart)
{
	int rows = song.getPatternRows(pattern);
	int channels = song.getChannels();
	std::vector<PendingCell> pending;

	std::istringstream in(text);
	std::string line;
	int row = rowStart;
	int lineNo = 0;
	while (std::getline(in, line))
	{
		lineNo++;
		std::string t = trim(line);
		if (t.empty() || t.compare(0, 3, "Row") == 0 || t.compare(0, 7, "Pattern") == 0 || t[0] == '#')
			continue;

		std::vector<std::string> segs;
		size_t start = 0;
		while (true)
		{
			size_t bar = line.find('|', start);
			segs.push_back(line.substr(start, bar == std::string::npos ? std::string::npos : bar - start));
			if (bar == std::string::npos)
				break;
			start = bar + 1;
		}
		// trailing '|' produces an empty last segment
		if (segs.size() > 1 && trim(segs.back()).empty())
			segs.pop_back();

		size_t first = 0;
		int thisRow = row;
		if (segs.size() > 1 && isAllDigits(trim(segs[0])))
		{
			thisRow = atoi(trim(segs[0]).c_str());
			first = 1;
		}
		if (thisRow < 0 || thisRow >= rows)
		{
			std::ostringstream e;
			e << "line " << lineNo << ": row " << thisRow << " out of range (pattern has " << rows << " rows)";
			throw ToolError(e.str());
		}

		for (size_t k = first; k < segs.size(); k++)
		{
			int ch = chStart + (int)(k - first);
			std::string cellText = trim(segs[k]);
			if (cellText.empty())
				continue; // blank segment = leave cell unchanged
			if (ch >= channels)
			{
				std::ostringstream e;
				e << "line " << lineNo << ": channel " << ch << " out of range (song has " << channels << " channels)";
				throw ToolError(e.str());
			}
			PendingCell pc;
			pc.row = thisRow;
			pc.channel = ch;
			std::string err;
			if (!CellText::parseCell(cellText, pc.cell, err))
			{
				std::ostringstream e;
				e << "line " << lineNo << ", channel " << ch << ": " << err;
				throw ToolError(e.str());
			}
			pending.push_back(pc);
		}
		row = thisRow + 1;
	}

	for (size_t i = 0; i < pending.size(); i++)
		song.setCell(pattern, pending[i].row, pending[i].channel, pending[i].cell);
	return (int)pending.size();
}

int Server::writePatternCells(int pattern, const Json& cells)
{
	if (!cells.isArray())
		throw ToolError("'cells' must be an array");
	int rows = song.getPatternRows(pattern);
	int channels = song.getChannels();
	std::vector<PendingCell> pending;

	for (size_t i = 0; i < cells.size(); i++)
	{
		const Json& cj = cells[i];
		std::ostringstream where;
		where << "cells[" << i << "]: ";
		if (!cj.isObject())
			throw ToolError(where.str() + "must be an object");
		int row = intArg(cj, "row", 0, true);
		int ch = intArg(cj, "channel", 0, true);
		if (row < 0 || row >= rows)
			throw ToolError(where.str() + "row out of range");
		if (ch < 0 || ch >= channels)
			throw ToolError(where.str() + "channel out of range");

		PendingCell pc;
		pc.row = row;
		pc.channel = ch;
		std::string err;

		if (const Json* full = arg(cj, "cell"))
		{
			if (!full->isString() || !CellText::parseCell(full->asString(), pc.cell, err))
				throw ToolError(where.str() + (err.empty() ? "'cell' must be a string" : err));
		}
		else
		{
			// start from the existing cell, override given fields
			pc.cell = song.getCell(pattern, row, ch);
			if (const Json* v = cj.find("note"))
			{
				if (v->isNull()) pc.cell.note = 0;
				else if (!v->isString() || !CellText::parseNote(v->asString(), pc.cell.note))
					throw ToolError(where.str() + "bad note (use e.g. C-4, F#3, ---, ===)");
			}
			if (const Json* v = cj.find("instrument"))
			{
				if (v->isNull()) pc.cell.instrument = 0;
				else if (v->isNumber())
				{
					if (v->asInt() < 0 || v->asInt() > SongModel::MaxInstruments)
						throw ToolError(where.str() + "instrument must be 0..128");
					pc.cell.instrument = v->asInt();
				}
				else if (!v->isString() || !CellText::parseInstrument(v->asString(), pc.cell.instrument))
					throw ToolError(where.str() + "bad instrument (integer 1..128 or two hex digits)");
			}
			if (const Json* v = cj.find("volume"))
			{
				if (v->isNull()) pc.cell.volume = 0;
				else if (v->isNumber())
				{
					if (v->asInt() < 0 || v->asInt() > 64)
						throw ToolError(where.str() + "numeric volume must be 0..64");
					pc.cell.volume = 0x10 + v->asInt();
				}
				else if (!v->isString() || !CellText::parseVolume(v->asString(), pc.cell.volume))
					throw ToolError(where.str() + "bad volume column value");
			}
			if (const Json* v = cj.find("effect"))
			{
				if (v->isNull()) { pc.cell.hasEffect = false; pc.cell.effect = pc.cell.operand = 0; }
				else if (!v->isString() || !CellText::parseEffect(v->asString(), pc.cell))
					throw ToolError(where.str() + "bad effect (e.g. A0F, F06, E91, or ... for none)");
			}
		}
		pending.push_back(pc);
	}

	for (size_t i = 0; i < pending.size(); i++)
		song.setCell(pattern, pending[i].row, pending[i].channel, pending[i].cell);
	return (int)pending.size();
}

void Server::registerTools()
{
	// --- song -------------------------------------------------------------
	{
		Json p = Json::object();
		p["channels"] = intProp("Number of channels (default 8)", 1, SongModel::MaxChannels);
		p["title"] = prop("string", "Song title (max 20 characters)");
		p["bpm"] = intProp("Tempo in BPM (default 125)", 32, 255);
		p["speed"] = intProp("Ticks per row (default 6)", 1, 31);
		add("song_new",
			"Discard the current song and start a new empty XM song with one empty 64-row pattern. "
			"Unsaved changes are lost.",
			schema(p), false,
			[this](const Json& a) {
				song.newSong(intArg(a, "channels", 8));
				if (arg(a, "title")) song.setTitle(strArg(a, "title", ""));
				if (arg(a, "bpm")) song.setBPM(intArg(a, "bpm", 125));
				if (arg(a, "speed")) song.setSpeed(intArg(a, "speed", 6));
				return jsonResult(songInfo());
			});
	}
	{
		Json p = Json::object();
		p["path"] = prop("string", "Path to a module file (.xm, .mod, .s3m, .it, ... anything MilkyTracker can load)");
		add("song_open",
			"Load a module file, replacing the current song. Non-XM formats are converted to XM in memory "
			"exactly like MilkyTracker does. Returns the song overview.",
			schema(p, {"path"}), false,
			[this](const Json& a) {
				song.open(strArg(a, "path", "", true));
				return jsonResult(songInfo());
			});
	}
	{
		Json p = Json::object();
		p["path"] = prop("string", "Destination file. Defaults to the path the song was opened from / last saved to.");
		Json f = prop("string", "File format; default derived from the extension (.mod -> mod, otherwise xm)");
		Json e = Json::array(); e.push_back("xm"); e.push_back("mod");
		f["enum"] = e;
		p["format"] = f;
		add("song_save",
			"Save the current song as FastTracker II .XM or ProTracker .MOD. Overwrites existing files.",
			schema(p), false,
			[this](const Json& a) {
				std::string warning;
				std::string format = song.save(strArg(a, "path", ""), strArg(a, "format", ""), warning);
				Json r = Json::object();
				r["saved"] = song.getPath();
				r["format"] = format;
				if (!warning.empty())
					r["warning"] = warning;
				return jsonResult(r);
			});
	}
	add("song_info",
		"Overview of the current song: title, channels, BPM/speed, order list, patterns with row counts, "
		"used instruments and estimated play length.",
		schema(Json::object()), true,
		[this](const Json&) { return jsonResult(songInfo()); });
	{
		Json p = Json::object();
		p["title"] = prop("string", "Song title (max 20 characters)");
		p["channels"] = intProp("Number of channels", 1, SongModel::MaxChannels);
		p["bpm"] = intProp("Tempo in BPM", 32, 255);
		p["speed"] = intProp("Ticks per row", 1, 31);
		p["restart"] = intProp("Order position the song loops back to", 0, 255);
		p["main_volume"] = intProp("Global volume 0..255", 0, 255);
		p["linear_frequencies"] = prop("boolean", "true = linear frequency table (XM default), false = Amiga periods");
		add("song_set", "Change song-level properties. Only the given fields are changed.",
			schema(p), false,
			[this](const Json& a) {
				if (arg(a, "title")) song.setTitle(strArg(a, "title", ""));
				if (arg(a, "channels")) song.setChannels(intArg(a, "channels", 8));
				if (arg(a, "bpm")) song.setBPM(intArg(a, "bpm", 125));
				if (arg(a, "speed")) song.setSpeed(intArg(a, "speed", 6));
				if (arg(a, "restart")) song.setRestart(intArg(a, "restart", 0));
				if (arg(a, "main_volume")) song.setMainVolume(intArg(a, "main_volume", 255));
				if (arg(a, "linear_frequencies")) song.setLinearFrequencies(boolArg(a, "linear_frequencies", true));
				return jsonResult(songInfo());
			});
	}

	// --- orders -----------------------------------------------------------
	{
		Json p = Json::object();
		Json o = prop("array", "Pattern index for each song position, e.g. [0,0,1,2]. Missing patterns are created empty (64 rows).");
		o["items"] = intProp("Pattern index", 0, 255);
		o["minItems"] = 1;
		o["maxItems"] = 255;
		p["orders"] = o;
		p["restart"] = intProp("Optional restart position", 0, 254);
		add("orders_set", "Replace the song's order list (the sequence of patterns that is played).",
			schema(p, {"orders"}), false,
			[this](const Json& a) {
				const Json* o = arg(a, "orders");
				if (!o || !o->isArray())
					throw ToolError("'orders' must be an array of integers");
				std::vector<int> orders;
				for (size_t i = 0; i < o->size(); i++)
				{
					if (!(*o)[i].isNumber())
						throw ToolError("'orders' must be an array of integers");
					orders.push_back((*o)[i].asInt());
				}
				song.setOrders(orders);
				if (arg(a, "restart")) song.setRestart(intArg(a, "restart", 0));
				Json r = Json::object();
				Json arr = Json::array();
				std::vector<int> cur = song.getOrders();
				for (size_t i = 0; i < cur.size(); i++)
					arr.push_back(cur[i]);
				r["orders"] = arr;
				r["restart"] = song.getRestart();
				r["patterns"] = song.getNumPatterns();
				return jsonResult(r);
			});
	}

	// --- patterns ---------------------------------------------------------
	Json rangeProps = Json::object();
	rangeProps["pattern"] = intProp("Pattern index (0-based)", 0, 255);
	rangeProps["row_start"] = intProp("First row (default 0)", 0, 255);
	rangeProps["row_end"] = intProp("Last row, inclusive (default last row)", 0, 255);
	rangeProps["channel_start"] = intProp("First channel (default 0)", 0, 31);
	rangeProps["channel_end"] = intProp("Last channel, inclusive (default last channel)", 0, 31);
	{
		Json p = rangeProps;
		Json f = prop("string", "text (default): tracker-style grid; json: list of non-empty cells");
		Json e = Json::array(); e.push_back("text"); e.push_back("json");
		f["enum"] = e;
		p["format"] = f;
		add("pattern_get",
			"Read pattern data. The text format shows one row per line: `005 | C-4 01 40 A0F | --- .. .. ... |` "
			"(row number, then one cell per channel: note, instrument hex, volume column, effect). "
			"See effects_reference for the notation.",
			schema(p, {"pattern"}), true,
			[this](const Json& a) {
				int pat = intArg(a, "pattern", 0, true);
				int rs = intArg(a, "row_start", 0), re = intArg(a, "row_end", -1);
				int cs = intArg(a, "channel_start", 0), ce = intArg(a, "channel_end", -1);
				if (strArg(a, "format", "text") == "json")
				{
					int rows = song.getPatternRows(pat);
					if (re < 0 || re >= rows) re = rows - 1;
					if (ce < 0 || ce >= song.getChannels()) ce = song.getChannels() - 1;
					Json cells = Json::array();
					for (int r = std::max(0, rs); r <= re; r++)
						for (int c = std::max(0, cs); c <= ce; c++)
						{
							Cell cell = song.getCell(pat, r, c);
							if (cell.isEmpty())
								continue;
							Json cj = Json::object();
							cj["row"] = r;
							cj["channel"] = c;
							cj["note"] = CellText::formatNote(cell.note);
							cj["instrument"] = cell.instrument;
							cj["volume"] = CellText::formatVolume(cell.volume);
							cj["effect"] = CellText::formatEffect(cell);
							cells.push_back(cj);
						}
					Json r = Json::object();
					r["pattern"] = pat;
					r["rows"] = rows;
					r["cells"] = cells;
					return jsonResult(r);
				}
				return textResult(patternText(pat, rs, re, cs, ce));
			});
	}
	{
		Json p = Json::object();
		p["pattern"] = intProp("Pattern index (0-based)", 0, 255);
		p["text"] = prop("string",
			"Rows in pattern_get text layout, one row per line, cells separated by '|'. A leading decimal row "
			"number (e.g. `012 |`) selects the row; otherwise lines fill consecutive rows from row_start. Cells "
			"fill channels from channel_start. A blank cell between bars leaves that cell unchanged; "
			"`--- .. .. ...` clears it. Header lines from pattern_get are ignored.");
		p["row_start"] = intProp("Row for the first line without row number (default 0)", 0, 255);
		p["channel_start"] = intProp("Channel of the first cell in each line (default 0)", 0, 31);
		Json cellSchema = Json::object();
		cellSchema["type"] = "object";
		Json cp = Json::object();
		cp["row"] = intProp("Row", 0, 255);
		cp["channel"] = intProp("Channel", 0, 31);
		cp["cell"] = prop("string", "Full cell text, e.g. 'C-4 01 40 A0F' (replaces the whole cell)");
		cp["note"] = prop("string", "Note like C-4, F#3, Db5; '---' empty; '===' key off");
		Json insP = Json::object();
		insP["description"] = "Instrument as integer 1..128, or hex string like '0A'; 0 or '..' for none";
		Json insTypes = Json::array(); insTypes.push_back("integer"); insTypes.push_back("string");
		insP["type"] = insTypes;
		cp["instrument"] = insP;
		Json volP = Json::object();
		volP["description"] = "Volume as integer 0..64, or volume column text ('40', '-4', 'p8', '..')";
		volP["type"] = insTypes;
		cp["volume"] = volP;
		cp["effect"] = prop("string", "Effect like 'A0F', 'F06', 'E91'; '...' for none");
		cellSchema["properties"] = cp;
		Json req = Json::array(); req.push_back("row"); req.push_back("channel");
		cellSchema["required"] = req;
		Json cells = prop("array", "Individual cell edits. Fields not given keep their current value.");
		cells["items"] = cellSchema;
		p["cells"] = cells;
		add("pattern_write",
			"Write notes/effects into a pattern, either as a text block (same layout as pattern_get) or as a "
			"list of cell edits. Input is validated first; on any error nothing is written.",
			schema(p, {"pattern"}), false,
			[this](const Json& a) {
				int pat = intArg(a, "pattern", 0, true);
				int n = 0;
				bool any = false;
				if (arg(a, "text"))
				{
					n += writePatternText(pat, strArg(a, "text", ""), intArg(a, "row_start", 0), intArg(a, "channel_start", 0));
					any = true;
				}
				if (const Json* c = arg(a, "cells"))
				{
					n += writePatternCells(pat, *c);
					any = true;
				}
				if (!any)
					throw ToolError("give either 'text' or 'cells'");
				std::ostringstream out;
				out << "Wrote " << n << " cell(s) to pattern " << pat << ".";
				return textResult(out.str());
			});
	}
	{
		Json p = Json::object();
		p["rows"] = intProp("Number of rows (default 64)", 1, 256);
		p["copy_from"] = intProp("Duplicate this existing pattern instead of creating an empty one", 0, 255);
		p["append_to_orders"] = prop("boolean", "Also append the new pattern to the end of the order list");
		add("pattern_new", "Create a new pattern (empty, or a copy of an existing one). Returns its index.",
			schema(p), false,
			[this](const Json& a) {
				int idx = song.newPattern(intArg(a, "rows", SongModel::DefaultRows), intArg(a, "copy_from", -1));
				if (boolArg(a, "append_to_orders", false))
				{
					std::vector<int> o = song.getOrders();
					o.push_back(idx);
					song.setOrders(o);
				}
				Json r = Json::object();
				r["pattern"] = idx;
				r["rows"] = song.getPatternRows(idx);
				Json arr = Json::array();
				std::vector<int> cur = song.getOrders();
				for (size_t i = 0; i < cur.size(); i++)
					arr.push_back(cur[i]);
				r["orders"] = arr;
				return jsonResult(r);
			});
	}
	{
		Json p = Json::object();
		p["pattern"] = intProp("Pattern index", 0, 255);
		p["rows"] = intProp("New number of rows", 1, 256);
		add("pattern_resize", "Change a pattern's row count. Shrinking drops rows at the end.",
			schema(p, {"pattern", "rows"}), false,
			[this](const Json& a) {
				int pat = intArg(a, "pattern", 0, true);
				song.resizePattern(pat, intArg(a, "rows", 64, true));
				std::ostringstream out;
				out << "Pattern " << pat << " now has " << song.getPatternRows(pat) << " rows.";
				return textResult(out.str());
			});
	}
	add("pattern_clear", "Erase all cells in a pattern, or in the given row/channel range.",
		schema(rangeProps, {"pattern"}), false,
		[this](const Json& a) {
			int pat = intArg(a, "pattern", 0, true);
			song.clearPattern(pat, intArg(a, "row_start", 0), intArg(a, "row_end", 255),
							  intArg(a, "channel_start", 0), intArg(a, "channel_end", 31));
			return textResult("Cleared.");
		});
	{
		Json p = rangeProps;
		p["semitones"] = intProp("Semitones to shift (negative = down, 12 = one octave)", -95, 95);
		p["instrument"] = intProp("Only transpose notes played with this instrument (1-based)", 1, 128);
		add("pattern_transpose",
			"Transpose notes in a pattern (or row/channel range). Notes that would leave the C-0..B-7 range are left unchanged.",
			schema(p, {"pattern", "semitones"}), false,
			[this](const Json& a) {
				int n = song.transpose(intArg(a, "pattern", 0, true), intArg(a, "semitones", 0, true),
									   intArg(a, "row_start", 0), intArg(a, "row_end", 255),
									   intArg(a, "channel_start", 0), intArg(a, "channel_end", 31),
									   intArg(a, "instrument", 0));
				std::ostringstream out;
				out << "Transposed " << n << " note(s).";
				return textResult(out.str());
			});
	}

	// --- instruments / samples ---------------------------------------------
	{
		Json p = Json::object();
		p["include_empty"] = prop("boolean", "Also list empty instrument slots (default false)");
		p["instrument"] = intProp("Only show this instrument", 1, 128);
		add("instrument_list", "List instruments with their samples (length, loop, volume, finetune, relative note).",
			schema(p), true,
			[this](const Json& a) {
				int only = intArg(a, "instrument", 0);
				bool all = boolArg(a, "include_empty", false);
				Json list = Json::array();
				for (int i = 1; i <= song.getNumInstruments(); i++)
				{
					if (only && i != only)
						continue;
					if (!all && !only && !song.instrumentIsUsed(i))
						continue;
					InstrumentInfo ins = song.getInstrument(i);
					Json ij = Json::object();
					ij["instrument"] = i;
					ij["hex"] = CellText::formatInstrument(i);
					ij["name"] = ins.name;
					Json smps = Json::array();
					for (size_t s = 0; s < ins.samples.size(); s++)
						smps.push_back(sampleJson(ins.samples[s]));
					ij["samples"] = smps;
					list.push_back(ij);
				}
				Json r = Json::object();
				r["instrument_slots"] = song.getNumInstruments();
				r["instruments"] = list;
				return jsonResult(r);
			});
	}
	{
		Json p = Json::object();
		p["instrument"] = intProp("Instrument (1-based)", 1, 128);
		p["name"] = prop("string", "New name (max 22 characters)");
		Json km = Json::object();
		km["type"] = "object";
		Json kp = Json::object();
		kp["sample"] = intProp("Sample slot 0..15", 0, 15);
		kp["from"] = prop("string", "Lowest note, e.g. C-0");
		kp["to"] = prop("string", "Highest note, e.g. B-7");
		km["properties"] = kp;
		Json kreq = Json::array(); kreq.push_back("sample"); kreq.push_back("from"); kreq.push_back("to");
		km["required"] = kreq;
		Json kmArr = prop("array", "Note ranges mapped to sample slots (for multi-sample instruments)");
		kmArr["items"] = km;
		p["keymap"] = kmArr;
		add("instrument_set", "Rename an instrument and/or set which sample plays for which note range.",
			schema(p, {"instrument"}), false,
			[this](const Json& a) {
				int ins = intArg(a, "instrument", 1, true);
				if (arg(a, "name"))
					song.setInstrumentName(ins, strArg(a, "name", ""));
				if (const Json* km = arg(a, "keymap"))
				{
					if (!km->isArray())
						throw ToolError("'keymap' must be an array");
					for (size_t i = 0; i < km->size(); i++)
					{
						const Json& e = (*km)[i];
						int from, to;
						if (!CellText::parseNote(strArg(e, "from", "", true), from) || from < 1 || from > 96 ||
							!CellText::parseNote(strArg(e, "to", "", true), to) || to < 1 || to > 96)
							throw ToolError("keymap notes must look like C-0 .. B-7");
						song.setKeymap(ins, intArg(e, "sample", 0, true), from, to);
					}
				}
				InstrumentInfo info = song.getInstrument(ins);
				Json r = Json::object();
				r["instrument"] = ins;
				r["name"] = info.name;
				return jsonResult(r);
			});
	}
	{
		Json p = Json::object();
		p["instrument"] = intProp("Instrument (1-based); instruments are created as needed", 1, 128);
		p["sample"] = intProp("Sample slot within the instrument (default 0)", 0, 15);
		p["path"] = prop("string", "Sample file: WAV, AIFF, IFF/8SVX or raw");
		Json ch = prop("string", "For stereo files: mix (default), left or right");
		Json e = Json::array(); e.push_back("mix"); e.push_back("left"); e.push_back("right");
		ch["enum"] = e;
		p["channel"] = ch;
		add("sample_load",
			"Load an audio file into an instrument's sample slot. If it is the instrument's only sample it is mapped "
			"to all notes, and an unnamed instrument takes the sample's name. A sample recorded at C-4 pitch plays "
			"at original pitch on note C-4 (adjust with sample_set relative_note/finetune).",
			schema(p, {"instrument", "path"}), false,
			[this](const Json& a) {
				std::string ch = strArg(a, "channel", "mix");
				int channel = ch == "left" ? 0 : ch == "right" ? 1 : -1;
				if (ch != "mix" && ch != "left" && ch != "right")
					throw ToolError("channel must be mix, left or right");
				int ins = intArg(a, "instrument", 1, true);
				SampleInfo s = song.loadSample(ins, intArg(a, "sample", 0), strArg(a, "path", "", true), channel);
				Json r = sampleJson(s);
				r["instrument"] = ins;
				return jsonResult(r);
			});
	}
	{
		Json p = Json::object();
		p["instrument"] = intProp("Instrument (1-based)", 1, 128);
		p["sample"] = intProp("Sample slot (default 0)", 0, 15);
		p["name"] = prop("string", "Sample name (max 22 characters)");
		p["volume"] = intProp("Default volume 0..64", 0, 64);
		p["panning"] = intProp("Default panning 0 (left) .. 128 (center) .. 255 (right)", 0, 255);
		p["finetune"] = intProp("Finetune -128..127 (128 steps = 1 semitone)", -128, 127);
		p["relative_note"] = intProp("Relative note in semitones, -96..95", -96, 95);
		Json loop = prop("string", "Loop mode");
		Json e = Json::array(); e.push_back("none"); e.push_back("forward"); e.push_back("pingpong");
		loop["enum"] = e;
		p["loop"] = loop;
		p["loop_start"] = prop("integer", "Loop start in sample frames");
		p["loop_length"] = prop("integer", "Loop length in sample frames");
		add("sample_set", "Change sample properties: name, volume, panning, tuning and loop.",
			schema(p, {"instrument"}), false,
			[this](const Json& a) {
				int ins = intArg(a, "instrument", 1, true);
				int smp = intArg(a, "sample", 0);
				TXMSample& s = song.sampleRef(ins, smp);
				SampleInfo cur = song.getSample(ins, smp);
				// validate everything first
				int vol = intArg(a, "volume", cur.volume);
				int pan = intArg(a, "panning", cur.panning);
				int fine = intArg(a, "finetune", cur.finetune);
				int rel = intArg(a, "relative_note", cur.relativeNote);
				std::string loop = strArg(a, "loop", cur.loop);
				long ls = intArg(a, "loop_start", (int)cur.loopStart);
				long ll = intArg(a, "loop_length", (int)cur.loopLength);
				if (vol < 0 || vol > 64) throw ToolError("volume must be 0..64");
				if (pan < 0 || pan > 255) throw ToolError("panning must be 0..255");
				if (fine < -128 || fine > 127) throw ToolError("finetune must be -128..127");
				if (rel < -96 || rel > 95) throw ToolError("relative_note must be -96..95");
				int loopType = loop == "none" ? 0 : loop == "forward" ? 1 : loop == "pingpong" ? 2 : -1;
				if (loopType < 0) throw ToolError("loop must be none, forward or pingpong");
				if (loopType)
				{
					if (!cur.length) throw ToolError("cannot loop an empty sample");
					if (!arg(a, "loop_length") && !cur.loopLength) { ls = 0; ll = cur.length; }
					if (ls < 0 || ll < 1 || (unsigned long)(ls + ll) > cur.length)
						throw ToolError("loop must lie within the sample (loop_start + loop_length <= length)");
				}
				if (arg(a, "name")) song.setSampleName(ins, smp, strArg(a, "name", ""));
				s.vol = (mp_ubyte)XModule::vol64to255(vol);
				s.pan = (mp_ubyte)pan;
				s.finetune = (mp_sbyte)fine;
				s.relnote = (mp_sbyte)rel;
				s.type = (mp_ubyte)((s.type & ~3) | loopType);
				if (loopType)
				{
					s.loopstart = (mp_uint32)ls;
					s.looplen = (mp_uint32)ll;
				}
				song.sampleChanged();
				Json r = sampleJson(song.getSample(ins, smp));
				r["instrument"] = ins;
				return jsonResult(r);
			});
	}
	{
		Json p = Json::object();
		p["instrument"] = intProp("Instrument (1-based)", 1, 128);
		p["sample"] = intProp("Sample slot (default 0)", 0, 15);
		add("sample_clear", "Delete a sample's audio data.",
			schema(p, {"instrument"}), false,
			[this](const Json& a) {
				song.clearSample(intArg(a, "instrument", 1, true), intArg(a, "sample", 0));
				return textResult("Sample cleared.");
			});
	}

	// --- rendering / reference ---------------------------------------------
	{
		Json p = Json::object();
		p["path"] = prop("string", "Output .wav file (overwritten)");
		p["from_order"] = intProp("First order position (default 0)", 0, 255);
		p["to_order"] = intProp("Last order position, inclusive (default last)", 0, 255);
		p["sample_rate"] = intProp("Sample rate (default 44100)", 8000, 192000);
		add("render_wav",
			"Render the current song (or an order range) to a 16-bit stereo WAV file with MilkyTracker's "
			"replay engine. Use this to listen to the result.",
			schema(p, {"path"}), false,
			[this](const Json& a) {
				std::string path = strArg(a, "path", "", true);
				int rate = intArg(a, "sample_rate", 44100);
				long frames = song.renderWAV(path, intArg(a, "from_order", 0), intArg(a, "to_order", -1), rate);
				Json r = Json::object();
				r["path"] = path;
				r["frames"] = (double)frames;
				r["seconds"] = (double)frames / rate;
				return jsonResult(r);
			});
	}
	add("effects_reference",
		"Cheat sheet for the pattern cell notation, FT2 effect commands, volume column and timing. "
		"Read this before writing patterns.",
		schema(Json::object()), true,
		[](const Json&) { return textResult(kEffectsReference); });
}

Json Server::callTool(const Json& params)
{
	std::string name = strArg(params, "name", "", true);
	Json args = Json::object();
	if (const Json* a = arg(params, "arguments"))
	{
		if (!a->isObject())
			throw ToolError("'arguments' must be an object");
		args = *a;
	}
	for (size_t i = 0; i < tools.size(); i++)
	{
		if (tools[i].name != name)
			continue;
		try
		{
			return tools[i].handler(args);
		}
		catch (const std::exception& e)
		{
			return textResult(std::string("Error: ") + e.what(), true);
		}
	}
	throw std::invalid_argument("unknown tool: " + name);
}

Json Server::listResources()
{
	Json list = Json::array();
	Json r = Json::object();
	r["uri"] = "milkytracker://song/info";
	r["name"] = "song-info";
	r["title"] = "Current song overview";
	r["mimeType"] = "application/json";
	list.push_back(r);
	r = Json::object();
	r["uri"] = "milkytracker://reference/effects";
	r["name"] = "effects-reference";
	r["title"] = "Pattern notation and effect reference";
	r["mimeType"] = "text/markdown";
	list.push_back(r);
	Json out = Json::object();
	out["resources"] = list;
	return out;
}

Json Server::readResource(const Json& params)
{
	std::string uri = strArg(params, "uri", "", true);
	std::string text, mime = "text/plain";
	if (uri == "milkytracker://song/info")
	{
		text = songInfo().dump();
		mime = "application/json";
	}
	else if (uri == "milkytracker://reference/effects")
	{
		text = kEffectsReference;
		mime = "text/markdown";
	}
	else if (uri.compare(0, 23, "milkytracker://pattern/") == 0)
	{
		std::string idx = uri.substr(23);
		if (!isAllDigits(idx))
			throw std::invalid_argument("bad pattern uri: " + uri);
		text = patternText(atoi(idx.c_str()), 0, -1, 0, -1);
	}
	else
		throw std::invalid_argument("unknown resource: " + uri);

	Json c = Json::object();
	c["uri"] = uri;
	c["mimeType"] = mime;
	c["text"] = text;
	Json contents = Json::array();
	contents.push_back(c);
	Json out = Json::object();
	out["contents"] = contents;
	return out;
}

Json Server::dispatch(const std::string& method, const Json& params)
{
	if (method == "initialize")
	{
		std::string requested = strArg(params, "protocolVersion", kDefaultProtocol);
		std::string version = kDefaultProtocol;
		for (size_t i = 0; i < sizeof(kSupportedProtocols) / sizeof(kSupportedProtocols[0]); i++)
			if (requested == kSupportedProtocols[i])
				version = requested;

		Json caps = Json::object();
		caps["tools"] = Json::object();
		caps["resources"] = Json::object();
		Json info = Json::object();
		info["name"] = kServerName;
		info["title"] = "MilkyTracker";
		info["version"] = MILKYTRACKER_VERSION_STRING + 13; // skip "MilkyTracker "
		Json r = Json::object();
		r["protocolVersion"] = version;
		r["capabilities"] = caps;
		r["serverInfo"] = info;
		r["instructions"] =
			"Edits one MilkyTracker song (XM/MOD module) in memory. Typical flow: song_new or song_open, "
			"read effects_reference, load samples with sample_load, write notes with pattern_write, arrange "
			"with orders_set, check with pattern_get / song_info, render_wav to listen, song_save to write the file. "
			"Nothing is written to disk until song_save.";
		initialized = true;
		return r;
	}
	if (method == "ping")
		return Json::object();
	if (method == "tools/list")
	{
		Json list = Json::array();
		for (size_t i = 0; i < tools.size(); i++)
		{
			Json t = Json::object();
			t["name"] = tools[i].name;
			t["description"] = tools[i].description;
			t["inputSchema"] = tools[i].inputSchema;
			Json ann = Json::object();
			ann["readOnlyHint"] = tools[i].readOnly;
			if (!tools[i].readOnly)
				ann["destructiveHint"] = tools[i].name == "song_new" || tools[i].name == "song_open" ||
										 tools[i].name == "song_save" || tools[i].name == "render_wav" ||
										 tools[i].name == "pattern_clear" || tools[i].name == "sample_clear";
			ann["openWorldHint"] = false;
			t["annotations"] = ann;
			list.push_back(t);
		}
		Json r = Json::object();
		r["tools"] = list;
		return r;
	}
	if (method == "tools/call")
		return callTool(params);
	if (method == "resources/list")
		return listResources();
	if (method == "resources/templates/list")
	{
		Json t = Json::object();
		t["uriTemplate"] = "milkytracker://pattern/{index}";
		t["name"] = "pattern";
		t["title"] = "Pattern data as text";
		t["mimeType"] = "text/plain";
		Json list = Json::array();
		list.push_back(t);
		Json r = Json::object();
		r["resourceTemplates"] = list;
		return r;
	}
	if (method == "resources/read")
		return readResource(params);
	throw std::logic_error("method not found: " + method);
}

void Server::handle(const Json& msg)
{
	if (!msg.isObject())
	{
		Json err = Json::object();
		err["code"] = -32600;
		err["message"] = "invalid request";
		Json resp = Json::object();
		resp["jsonrpc"] = "2.0";
		resp["id"] = Json();
		resp["error"] = err;
		send(resp);
		return;
	}

	const Json* id = msg.find("id");
	const Json* method = msg.find("method");
	if (!method || !method->isString())
		return; // a response or garbage: nothing to answer

	bool isNotification = (id == NULL);
	if (isNotification)
		return; // notifications/initialized, notifications/cancelled, ...

	Json params = Json::object();
	if (const Json* p = msg.find("params"))
		if (p->isObject())
			params = *p;

	Json resp = Json::object();
	resp["jsonrpc"] = "2.0";
	resp["id"] = *id;
	try
	{
		resp["result"] = dispatch(method->asString(), params);
	}
	catch (const std::logic_error& e)
	{
		Json err = Json::object();
		bool notFound = dynamic_cast<const std::invalid_argument*>(&e) == NULL;
		err["code"] = notFound ? -32601 : -32602;
		err["message"] = e.what();
		resp["error"] = err;
	}
	catch (const std::exception& e)
	{
		Json err = Json::object();
		err["code"] = -32602;
		err["message"] = e.what();
		resp["error"] = err;
	}
	send(resp);
}

void Server::run()
{
	std::string line;
	while (std::getline(std::cin, line))
	{
		if (!line.empty() && line[line.size() - 1] == '\r')
			line.erase(line.size() - 1);
		if (line.find_first_not_of(" \t") == std::string::npos)
			continue;
		Json msg;
		try
		{
			msg = Json::parse(line);
		}
		catch (const std::exception& e)
		{
			Json err = Json::object();
			err["code"] = -32700;
			err["message"] = e.what();
			Json resp = Json::object();
			resp["jsonrpc"] = "2.0";
			resp["id"] = Json();
			resp["error"] = err;
			send(resp);
			continue;
		}
		handle(msg);
	}
}

} // namespace

int main(int argc, const char* argv[])
{
	for (int i = 1; i < argc; i++)
	{
		if (!strcmp(argv[i], "--version") || !strcmp(argv[i], "-v"))
		{
			printf("milkymcp (%s)\n", MILKYTRACKER_VERSION_STRING);
			return 0;
		}
		if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h"))
		{
			printf("milkymcp - Model Context Protocol server for MilkyTracker modules\n\n"
				   "Usage: milkymcp\n\n"
				   "Speaks MCP (JSON-RPC 2.0) over stdin/stdout. Register it with an MCP client, e.g.\n"
				   "  claude mcp add milkytracker -- milkymcp\n");
			return 0;
		}
	}

	// stdout carries the protocol only: keep a private handle to it and point
	// fd 1 at stderr so stray printf()s in the replay/loader code can't corrupt it
	int protoFd = dup(fileno(stdout));
	if (protoFd >= 0)
	{
		FILE* f = fdopen(protoFd, "wb");
		if (f)
		{
			fflush(stdout);
			dup2(fileno(stderr), fileno(stdout));
			protocolOut = f;
		}
	}
#ifdef _WIN32
	_setmode(_fileno(stdin), _O_BINARY);
	_setmode(fileno(protocolOut), _O_BINARY);
#endif

	Server server;
	server.run();
	return 0;
}
