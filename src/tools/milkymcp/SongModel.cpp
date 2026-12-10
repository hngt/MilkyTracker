/*
 *  tools/milkymcp/SongModel.cpp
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

#include "SongModel.h"

#include "XModule.h"
#include "XMFile.h"
#include "SampleLoaderGeneric.h"
#include "PatternTools.h"
#include "ModuleServices.h"
#include "SongLengthEstimator.h"
#include "PPSystem.h"
#include "version.h"

#include <cstring>
#include <cstdio>
#include <cstdarg>
#include <cctype>
#include <stdexcept>
#include <algorithm>

namespace
{
	std::string fmt(const char* format, ...)
	{
		char buf[512];
		va_list ap;
		va_start(ap, format);
		vsnprintf(buf, sizeof(buf), format, ap);
		va_end(ap);
		return buf;
	}

	void fail(const std::string& msg)
	{
		throw std::runtime_error(msg);
	}

	// module strings are fixed size, not necessarily terminated, and may contain
	// arbitrary bytes: make them safe for JSON / display
	std::string cleanString(const char* str, size_t maxLen)
	{
		std::string out;
		for (size_t i = 0; i < maxLen && str[i]; i++)
		{
			unsigned char c = (unsigned char)str[i];
			out += (c >= 32 && c < 127) ? (char)c : ' ';
		}
		size_t end = out.find_last_not_of(' ');
		return end == std::string::npos ? std::string() : out.substr(0, end + 1);
	}

	void storeString(char* dst, size_t dstSize, const std::string& src, size_t limit)
	{
		memset(dst, 0, dstSize);
		size_t len = std::min(src.size(), std::min(limit, dstSize));
		memcpy(dst, src.data(), len);
	}

	std::string lower(std::string s)
	{
		for (size_t i = 0; i < s.size(); i++)
			s[i] = (char)tolower((unsigned char)s[i]);
		return s;
	}

	int hexDigit(char c)
	{
		if (c >= '0' && c <= '9') return c - '0';
		if (c >= 'a' && c <= 'f') return c - 'a' + 10;
		if (c >= 'A' && c <= 'F') return c - 'A' + 10;
		return -1;
	}

	bool parseHex(const std::string& tok, int& value)
	{
		if (tok.empty() || tok.size() > 2)
			return false;
		int v = 0;
		for (size_t i = 0; i < tok.size(); i++)
		{
			int d = hexDigit(tok[i]);
			if (d < 0)
				return false;
			v = (v << 4) | d;
		}
		value = v;
		return true;
	}

	bool isEmptyToken(const std::string& tok)
	{
		if (tok.empty())
			return true;
		for (size_t i = 0; i < tok.size(); i++)
			if (tok[i] != '.' && tok[i] != '-')
				return false;
		return true;
	}

	const char* const noteNames[12] = { "C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-" };

	// volume column command symbols for high nibble 0x6..0xF
	const char volSymbols[] = "-+dusvplrm";

	bool isValidFT2Effect(int eff)
	{
		for (int i = 0; i < XModule::numValidXMEffects; i++)
			if (XModule::validXMEffects[i] == eff)
				return true;
		return false;
	}

	char base36(int v)
	{
		return (char)(v < 10 ? '0' + v : 'A' + v - 10);
	}
}

// ---------------------------------------------------------------------------
// Cell text conversion
// ---------------------------------------------------------------------------

std::string CellText::formatNote(int note)
{
	if (note == 0)
		return "---";
	if (note >= NoteOff)
		return "===";
	if (note < 1 || note > 96)
		return "???";
	return std::string(noteNames[(note - 1) % 12]) + (char)('0' + (note - 1) / 12);
}

std::string CellText::formatInstrument(int ins)
{
	if (!ins)
		return "..";
	return fmt("%02X", ins);
}

std::string CellText::formatVolume(int vol)
{
	if (vol == 0)
		return "..";
	if (vol >= 0x10 && vol <= 0x50)
		return fmt("%02X", vol - 0x10);
	if (vol >= 0x60)
		return fmt("%c%X", volSymbols[(vol >> 4) - 6], vol & 0xF);
	return "..";
}

std::string CellText::formatEffect(const Cell& c)
{
	if (!c.hasEffect)
		return "...";
	return fmt("%c%02X", base36(c.effect), c.operand);
}

std::string CellText::formatCell(const Cell& c)
{
	return formatNote(c.note) + " " + formatInstrument(c.instrument) + " " +
		   formatVolume(c.volume) + " " + formatEffect(c);
}

bool CellText::parseNote(const std::string& tokIn, int& note)
{
	std::string tok = lower(tokIn);
	if (isEmptyToken(tok))
	{
		note = 0;
		return true;
	}
	if (tok == "===" || tok == "off" || tok == "^^^" || tok == "keyoff" || tok == "key-off")
	{
		note = NoteOff;
		return true;
	}
	static const int base[7] = { 9, 11, 0, 2, 4, 5, 7 }; // a b c d e f g
	if (tok.size() < 2 || tok[0] < 'a' || tok[0] > 'g')
		return false;
	int semitone = base[tok[0] - 'a'];
	size_t p = 1;
	if (tok[p] == '#' || tok[p] == 's') { semitone++; p++; }
	else if (tok[p] == 'b') { semitone--; p++; }
	else if (tok[p] == '-') { p++; }
	if (p != tok.size() - 1 || !isdigit((unsigned char)tok[p]))
		return false;
	int octave = tok[p] - '0';
	int n = octave * 12 + semitone + 1;
	if (n < 1 || n > 96)
		return false;
	note = n;
	return true;
}

bool CellText::parseInstrument(const std::string& tok, int& ins)
{
	if (isEmptyToken(tok))
	{
		ins = 0;
		return true;
	}
	int v;
	if (!parseHex(tok, v) || v > SongModel::MaxInstruments)
		return false;
	ins = v;
	return true;
}

bool CellText::parseVolume(const std::string& tok, int& vol)
{
	if (isEmptyToken(tok))
	{
		vol = 0;
		return true;
	}
	if (tok.size() != 2)
		return false;
	// set volume: 00..40 (hex)
	if (tok[0] >= '0' && tok[0] <= '4')
	{
		int v;
		if (!parseHex(tok, v) || v > 0x40)
			return false;
		vol = 0x10 + v;
		return true;
	}
	const char* sym = strchr(volSymbols, tolower((unsigned char)tok[0]));
	int d = hexDigit(tok[1]);
	if (!sym || !*sym || d < 0)
		return false;
	vol = (((int)(sym - volSymbols) + 6) << 4) | d;
	return true;
}

bool CellText::parseEffect(const std::string& tok, Cell& c)
{
	if (isEmptyToken(tok))
	{
		c.hasEffect = false;
		c.effect = c.operand = 0;
		return true;
	}
	if (tok.size() != 3)
		return false;
	char e = (char)toupper((unsigned char)tok[0]);
	int eff;
	if (e >= '0' && e <= '9') eff = e - '0';
	else if (e >= 'A' && e <= 'Z') eff = e - 'A' + 10;
	else return false;
	if (!isValidFT2Effect(eff))
		return false;
	int op;
	if (!parseHex(tok.substr(1), op))
		return false;
	c.effect = eff;
	c.operand = op;
	c.hasEffect = !(eff == 0 && op == 0);
	return true;
}

bool CellText::parseCell(const std::string& text, Cell& c, std::string& error)
{
	std::vector<std::string> toks;
	std::string cur;
	for (size_t i = 0; i <= text.size(); i++)
	{
		char ch = i < text.size() ? text[i] : ' ';
		if (ch == ' ' || ch == '\t')
		{
			if (!cur.empty())
				toks.push_back(cur);
			cur.clear();
		}
		else
			cur += ch;
	}
	if (toks.size() > 4)
	{
		error = "too many fields in cell '" + text + "' (expected: note instrument volume effect)";
		return false;
	}
	toks.resize(4);
	c = Cell();
	if (!parseNote(toks[0], c.note))
	{
		error = "bad note '" + toks[0] + "' (use e.g. C-4, F#3, Db5, --- for empty, === for key off)";
		return false;
	}
	if (!parseInstrument(toks[1], c.instrument))
	{
		error = "bad instrument '" + toks[1] + "' (two hex digits 01..80, or ..)";
		return false;
	}
	if (!parseVolume(toks[2], c.volume))
	{
		error = "bad volume column '" + toks[2] + "' (00..40 hex, or one of -+dusvplrm followed by a hex digit, or ..)";
		return false;
	}
	if (!parseEffect(toks[3], c))
	{
		error = "bad effect '" + toks[3] + "' (effect letter 0-9,A-H,K,L,P,R,T,X followed by two hex digits, or ...)";
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------
// SongModel
// ---------------------------------------------------------------------------

SongModel::SongModel() :
	module(NULL),
	originalFormat("xm"),
	modified(false)
{
	newSong(8);
}

SongModel::~SongModel()
{
	delete module;
}

void SongModel::initInstrument(int i)
{
	TXMInstrument& ins = module->instr[i];
	memset(&ins, 0, sizeof(ins));
	for (int j = 0; j < 120; j++)
		ins.snum[j] = (mp_sword)(i * SamplesPerInstrument);
	ins.samp = SamplesPerInstrument;
	for (int j = 0; j < SamplesPerInstrument; j++)
	{
		TXMSample& s = module->smp[i * SamplesPerInstrument + j];
		if (s.sample)
			module->freeSampleMem((mp_ubyte*)s.sample);
		memset(&s, 0, sizeof(TXMSample));
		s.vol = 0xFF;
		s.pan = 0x80;
		s.flags = 3;
		s.volfade = 1024;
	}
}

// mirror of ModuleEditor::convertInstrument / validateInstruments (minus the
// GUI-only lookup tables): every instrument owns sample slots i*16..i*16+15
void SongModel::normalizeInstruments()
{
	for (int i = 0; i < module->header.insnum; i++)
	{
		TXMInstrument& ins = module->instr[i];
		for (int j = 0; j < 120; j++)
		{
			if (ins.snum[j] < i * SamplesPerInstrument || ins.snum[j] >= (i + 1) * SamplesPerInstrument)
				ins.snum[j] = (mp_sword)(i * SamplesPerInstrument);
		}
		ins.samp = SamplesPerInstrument;
		for (int j = 0; j < SamplesPerInstrument; j++)
		{
			TXMSample& s = module->smp[i * SamplesPerInstrument + j];
			s.flags = 3;
			if (!s.sample)
			{
				s.vol = 0xFF;
				s.pan = 0x80;
			}
		}
	}
}

void SongModel::allocatePattern(int p, int rows)
{
	TXMPattern& pat = module->phead[p];
	delete[] pat.patternData;
	pat.len = 0;
	pat.ptype = 0;
	pat.patdata = 0;
	pat.rows = (mp_uword)rows;
	pat.channum = MaxChannels;
	pat.effnum = 2;
	size_t size = (size_t)rows * MaxChannels * 6;
	pat.patternData = new mp_ubyte[size];
	memset(pat.patternData, 0, size);
}

// widen a pattern to the tracker's in-memory layout: 32 channels, 2 effect slots
void SongModel::ensurePatternLayout(int p)
{
	TXMPattern& pat = module->phead[p];
	if (!pat.patternData || !pat.rows)
	{
		allocatePattern(p, DefaultRows);
		return;
	}
	if (pat.channum == MaxChannels && pat.effnum == 2)
		return;

	int rows = pat.rows;
	int oldCh = pat.channum, oldEff = pat.effnum;
	int oldSlot = oldEff * 2 + 2;
	mp_ubyte* old = pat.patternData;
	pat.patternData = NULL;
	allocatePattern(p, rows);
	for (int r = 0; r < rows; r++)
	{
		for (int c = 0; c < std::min(oldCh, (int)MaxChannels); c++)
		{
			const mp_ubyte* src = old + (r * oldCh + c) * oldSlot;
			mp_ubyte* dst = pat.patternData + (r * MaxChannels + c) * 6;
			dst[0] = src[0];
			dst[1] = src[1];
			if (oldEff == 1)
			{
				// single effect: that is the effect column
				dst[4] = src[2];
				dst[5] = src[3];
			}
			else
			{
				for (int e = 0; e < 2 && e < oldEff; e++)
				{
					dst[2 + e * 2] = src[2 + e * 2];
					dst[3 + e * 2] = src[3 + e * 2];
				}
			}
		}
	}
	delete[] old;
}

void SongModel::newSong(int channels)
{
	if (channels < 1 || channels > MaxChannels)
		fail(fmt("channels must be between 1 and %d", (int)MaxChannels));

	XModule* m = new XModule();
	delete module;
	module = m;
	module->createEmptySong(true, true, channels);
	normalizeInstruments();
	module->header.patnum = 1;
	allocatePattern(0, DefaultRows);
	module->postProcessSamples();
	path.clear();
	originalFormat = "xm";
	modified = false;
}

void SongModel::open(const std::string& file)
{
	if (!XMFile::exists(file.c_str()))
		fail("file not found: " + file);

	XModule* m = new XModule();
	mp_sint32 res = m->loadModule(file.c_str());
	if (res != MP_OK)
	{
		delete m;
		fail(res == MP_UNKNOWN_FORMAT ? "unknown module format: " + file : fmt("failed to load module (error %d): ", (int)res) + file);
	}

	XModule::ModuleTypes type = m->getType();
	std::string format = "xm";

	if (type != XModule::ModuleType_XM)
	{
		// same as the tracker: convert foreign formats by round tripping through XM
		switch (type)
		{
			case XModule::ModuleType_MOD: format = "mod"; break;
			case XModule::ModuleType_S3M: format = "s3m"; break;
			case XModule::ModuleType_IT: format = "it"; break;
			case XModule::ModuleType_MTM: format = "mtm"; break;
			case XModule::ModuleType_669: format = "669"; break;
			default: format = "other"; break;
		}

		mp_ubyte oneShot[256];
		memset(oneShot, 0, sizeof(oneShot));
		if (type == XModule::ModuleType_MOD)
			for (int i = 0; i < m->header.insnum && i < 256; i++)
			{
				mp_sint32 snum = m->instr[i].snum[0];
				if (snum >= 0)
					oneShot[i] = m->smp[snum].type & 32;
			}

		PPSystemString tempFile(System::getTempFileName());
		bool ok = m->saveExtendedModule(tempFile) == MP_OK && m->loadModule(tempFile) == MP_OK;
		XMFile::remove(tempFile);
		if (!ok)
		{
			delete m;
			fail("failed to convert module to XM: " + file);
		}

		if (type == XModule::ModuleType_MOD)
			for (int i = 0; i < m->header.insnum && i < 256; i++)
			{
				mp_sint32 snum = m->instr[i].snum[0];
				if (snum >= 0 && oneShot[i])
					m->smp[snum].type |= 32;
			}
	}

	if (m->header.channum > MaxChannels)
	{
		int ch = m->header.channum;
		delete m;
		fail(fmt("module has %d channels, MilkyTracker supports at most %d", ch, (int)MaxChannels));
	}

	delete module;
	module = m;
	normalizeInstruments();
	if (module->header.patnum == 0)
		module->header.patnum = 1;
	for (int p = 0; p < module->header.patnum; p++)
		ensurePatternLayout(p);
	module->postProcessSamples();

	path = file;
	originalFormat = format;
	modified = false;
}

std::string SongModel::save(const std::string& fileIn, const std::string& formatIn, std::string& warning)
{
	std::string file = fileIn.empty() ? path : fileIn;
	if (file.empty())
		fail("no file name given and the song has never been saved");

	std::string format = lower(formatIn);
	if (format.empty())
	{
		std::string ext = lower(file.size() > 4 ? file.substr(file.size() - 4) : file);
		format = ext == ".mod" ? "mod" : "xm";
	}

	mp_sint32 res;
	if (format == "xm")
	{
		res = module->saveExtendedModule(file.c_str(), MILKYTRACKER_VERSION_STRING);
	}
	else if (format == "mod")
	{
		switch (module->isPTCompatible())
		{
			case XModule::IsPTCompatibleErrorCodeNoError: break;
			case XModule::IsPTCompatibleErrorCodeTooManyInstruments:
				warning = "more than 31 instruments are used; extra instruments are dropped"; break;
			case XModule::IsPTCompatibleErrorCodeLinearFrequencyUsed:
				warning = "song uses linear frequencies; MOD uses Amiga periods so playback may differ"; break;
			case XModule::IsPTCompatibleErrorCodeIncompatibleSamples:
				warning = "some samples are not ProTracker compatible (16 bit, too long, ping-pong loops or relative note)"; break;
			case XModule::IsPTCompatibleErrorCodeIncompatibleInstruments:
				warning = "some instruments use more than one sample or envelopes; only the first sample is kept"; break;
			case XModule::IsPTCompatibleErrorCodeIncompatiblePatterns:
				warning = "patterns use rows, notes, volume column or effects that ProTracker cannot represent"; break;
		}
		res = module->saveProtrackerModule(file.c_str());
	}
	else
	{
		fail("format must be 'xm' or 'mod'");
		return "";
	}

	if (res != MP_OK)
		fail(fmt("failed to write %s (error %d)", file.c_str(), (int)res));

	path = file;
	modified = false;
	return format;
}

std::string SongModel::getTitle() const
{
	return cleanString(module->header.name, 20);
}

void SongModel::setTitle(const std::string& title)
{
	storeString(module->header.name, sizeof(module->header.name), title, 20);
	modified = true;
}

int SongModel::getChannels() const { return module->header.channum; }

void SongModel::setChannels(int channels)
{
	if (channels < 1 || channels > MaxChannels)
		fail(fmt("channels must be between 1 and %d", (int)MaxChannels));
	module->header.channum = (mp_uword)channels;
	modified = true;
}

int SongModel::getBPM() const { return module->header.speed; }

void SongModel::setBPM(int bpm)
{
	if (bpm < 32 || bpm > 255)
		fail("bpm must be between 32 and 255");
	module->header.speed = (mp_uword)bpm;
	modified = true;
}

int SongModel::getSpeed() const { return module->header.tempo; }

void SongModel::setSpeed(int speed)
{
	if (speed < 1 || speed > 31)
		fail("speed (ticks per row) must be between 1 and 31");
	module->header.tempo = (mp_uword)speed;
	modified = true;
}

int SongModel::getRestart() const { return module->header.restart; }

void SongModel::setRestart(int restart)
{
	if (restart < 0 || restart >= module->header.ordnum)
		fail(fmt("restart position must be between 0 and %d", module->header.ordnum - 1));
	module->header.restart = (mp_uword)restart;
	modified = true;
}

int SongModel::getMainVolume() const { return module->header.mainvol; }

void SongModel::setMainVolume(int vol)
{
	if (vol < 0 || vol > 255)
		fail("main volume must be between 0 and 255");
	module->header.mainvol = (mp_uword)vol;
	modified = true;
}

bool SongModel::usesLinearFrequencies() const { return (module->header.freqtab & 1) != 0; }

void SongModel::setLinearFrequencies(bool linear)
{
	module->header.freqtab = (module->header.freqtab & ~1) | (linear ? 1 : 0);
	modified = true;
}

std::vector<int> SongModel::getOrders() const
{
	std::vector<int> out;
	for (int i = 0; i < module->header.ordnum; i++)
		out.push_back(module->header.ord[i]);
	return out;
}

void SongModel::setOrders(const std::vector<int>& orders)
{
	if (orders.empty() || orders.size() > 255)
		fail("order list must contain between 1 and 255 entries");
	int maxRef = 0;
	for (size_t i = 0; i < orders.size(); i++)
	{
		if (orders[i] < 0 || orders[i] >= MaxPatterns)
			fail(fmt("pattern index %d out of range (0..%d)", orders[i], MaxPatterns - 1));
		maxRef = std::max(maxRef, orders[i]);
	}
	for (int p = module->header.patnum; p <= maxRef; p++)
		allocatePattern(p, DefaultRows);
	if (maxRef >= module->header.patnum)
		module->header.patnum = (mp_uword)(maxRef + 1);

	memset(module->header.ord, 0, sizeof(module->header.ord));
	for (size_t i = 0; i < orders.size(); i++)
		module->header.ord[i] = (mp_ubyte)orders[i];
	module->header.ordnum = (mp_uword)orders.size();
	if (module->header.restart >= module->header.ordnum)
		module->header.restart = 0;
	modified = true;
}

int SongModel::getNumPatterns() const { return module->header.patnum; }

TXMPattern& SongModel::checkedPattern(int p) const
{
	if (p < 0 || p >= module->header.patnum)
		fail(fmt("pattern %d does not exist (song has %d patterns: 0..%d)", p, module->header.patnum, module->header.patnum - 1));
	return module->phead[p];
}

int SongModel::getPatternRows(int p) const
{
	return checkedPattern(p).rows;
}

int SongModel::newPattern(int rows, int copyFrom)
{
	if (module->header.patnum >= MaxPatterns)
		fail("maximum number of patterns (256) reached");
	int p = module->header.patnum;
	if (copyFrom >= 0)
	{
		TXMPattern& src = checkedPattern(copyFrom);
		allocatePattern(p, src.rows);
		memcpy(module->phead[p].patternData, src.patternData, (size_t)src.rows * MaxChannels * 6);
	}
	else
	{
		if (rows < 1 || rows > MaxRows)
			fail(fmt("rows must be between 1 and %d", (int)MaxRows));
		allocatePattern(p, rows);
	}
	module->header.patnum++;
	modified = true;
	return p;
}

void SongModel::resizePattern(int p, int rows)
{
	TXMPattern& pat = checkedPattern(p);
	if (rows < 1 || rows > MaxRows)
		fail(fmt("rows must be between 1 and %d", (int)MaxRows));
	if (rows == pat.rows)
		return;
	int oldRows = pat.rows;
	mp_ubyte* old = pat.patternData;
	pat.patternData = NULL;
	allocatePattern(p, rows);
	memcpy(module->phead[p].patternData, old, (size_t)std::min(oldRows, rows) * MaxChannels * 6);
	delete[] old;
	modified = true;
}

void SongModel::checkCell(int p, int row, int channel) const
{
	TXMPattern& pat = checkedPattern(p);
	if (row < 0 || row >= pat.rows)
		fail(fmt("row %d out of range for pattern %d (0..%d)", row, p, pat.rows - 1));
	if (channel < 0 || channel >= module->header.channum)
		fail(fmt("channel %d out of range (song has %d channels: 0..%d)", channel, module->header.channum, module->header.channum - 1));
}

Cell SongModel::getCell(int p, int row, int channel) const
{
	checkCell(p, row, channel);
	const TXMPattern& pat = module->phead[p];
	const mp_ubyte* slot = pat.patternData + (row * pat.channum + channel) * 6;

	Cell c;
	c.note = slot[0];
	c.instrument = slot[1];

	pp_int32 eff = slot[2], op = slot[3];
	PatternTools::convertEffectsToFT2(eff, op);
	c.volume = PatternTools::getVolumeFromEffect(eff, op);

	eff = slot[4];
	op = slot[5];
	PatternTools::convertEffectsToFT2(eff, op);
	c.effect = eff;
	c.operand = op;
	c.hasEffect = !(eff == 0 && op == 0);
	return c;
}

void SongModel::setCell(int p, int row, int channel, const Cell& c)
{
	checkCell(p, row, channel);
	TXMPattern& pat = module->phead[p];
	mp_ubyte* slot = pat.patternData + (row * pat.channum + channel) * 6;

	slot[0] = (mp_ubyte)c.note;
	slot[1] = (mp_ubyte)c.instrument;

	pp_int32 eff = 0, op = 0;
	if (c.volume)
		PatternTools::convertVolumeToEffect(c.volume, eff, op);
	slot[2] = (mp_ubyte)eff;
	slot[3] = (mp_ubyte)op;

	eff = op = 0;
	if (c.hasEffect)
	{
		eff = c.effect;
		op = c.operand;
		// same as PatternEditor::writeEffect
		PatternTools::convertEffectsFromFT2(eff, op);
		if (eff == 0x40)
		{
			eff = 0x41;
			op &= 0x0F;
		}
		else if (eff > 0x42)
			eff = 0x42;
	}
	slot[4] = (mp_ubyte)eff;
	slot[5] = (mp_ubyte)op;
	modified = true;
}

void SongModel::clearPattern(int p, int rowStart, int rowEnd, int chStart, int chEnd)
{
	TXMPattern& pat = checkedPattern(p);
	rowEnd = std::min(rowEnd, (int)pat.rows - 1);
	chEnd = std::min(chEnd, (int)module->header.channum - 1);
	for (int r = std::max(0, rowStart); r <= rowEnd; r++)
		for (int c = std::max(0, chStart); c <= chEnd; c++)
			memset(pat.patternData + (r * pat.channum + c) * 6, 0, 6);
	modified = true;
}

int SongModel::transpose(int p, int semitones, int rowStart, int rowEnd, int chStart, int chEnd, int onlyInstrument)
{
	TXMPattern& pat = checkedPattern(p);
	rowEnd = std::min(rowEnd, (int)pat.rows - 1);
	chEnd = std::min(chEnd, (int)module->header.channum - 1);
	int changed = 0;
	for (int r = std::max(0, rowStart); r <= rowEnd; r++)
		for (int c = std::max(0, chStart); c <= chEnd; c++)
		{
			mp_ubyte* slot = pat.patternData + (r * pat.channum + c) * 6;
			if (slot[0] < 1 || slot[0] > 96)
				continue;
			if (onlyInstrument > 0 && slot[1] != onlyInstrument)
				continue;
			int n = slot[0] + semitones;
			if (n < 1 || n > 96)
				continue;
			slot[0] = (mp_ubyte)n;
			changed++;
		}
	if (changed)
		modified = true;
	return changed;
}

int SongModel::getNumInstruments() const { return module->header.insnum; }

const TXMSample& SongModel::sampleConst(int ins, int smp) const
{
	if (ins < 1 || ins > MaxInstruments)
		fail(fmt("instrument must be between 1 and %d", (int)MaxInstruments));
	if (smp < 0 || smp >= SamplesPerInstrument)
		fail(fmt("sample must be between 0 and %d", SamplesPerInstrument - 1));
	return module->smp[(ins - 1) * SamplesPerInstrument + smp];
}

TXMSample& SongModel::sampleRef(int ins, int smp)
{
	if (ins > module->header.insnum)
		fail(fmt("instrument %d does not exist (song has %d instruments)", ins, module->header.insnum));
	return const_cast<TXMSample&>(sampleConst(ins, smp));
}

void SongModel::sampleChanged()
{
	module->postProcessSamples();
	modified = true;
}

SampleInfo SongModel::getSample(int ins, int smp) const
{
	const TXMSample& s = sampleConst(ins, smp);
	SampleInfo info;
	info.index = smp;
	info.name = cleanString(s.name, 22);
	info.length = s.sample ? s.samplen : 0;
	info.bits = (s.type & 16) ? 16 : 8;
	switch (s.type & 3)
	{
		case 1: info.loop = "forward"; break;
		case 2: info.loop = "pingpong"; break;
		default: info.loop = "none"; break;
	}
	info.loopStart = s.loopstart;
	info.loopLength = s.looplen;
	info.volume = (int)XModule::vol255to64(s.vol);
	info.panning = s.pan;
	info.finetune = s.finetune;
	info.relativeNote = s.relnote;
	return info;
}

bool SongModel::instrumentIsUsed(int ins) const
{
	if (ins < 1 || ins > module->header.insnum)
		return false;
	if (!cleanString(module->instr[ins - 1].name, 22).empty())
		return true;
	for (int j = 0; j < SamplesPerInstrument; j++)
	{
		const TXMSample& s = module->smp[(ins - 1) * SamplesPerInstrument + j];
		if (s.sample && s.samplen)
			return true;
	}
	return false;
}

InstrumentInfo SongModel::getInstrument(int ins) const
{
	if (ins < 1 || ins > module->header.insnum)
		fail(fmt("instrument %d does not exist (song has %d instruments)", ins, module->header.insnum));
	InstrumentInfo info;
	info.index = ins;
	info.name = cleanString(module->instr[ins - 1].name, 22);
	for (int j = 0; j < SamplesPerInstrument; j++)
	{
		const TXMSample& s = module->smp[(ins - 1) * SamplesPerInstrument + j];
		if (s.sample && s.samplen)
			info.samples.push_back(getSample(ins, j));
	}
	return info;
}

void SongModel::setInstrumentName(int ins, const std::string& name)
{
	if (ins < 1 || ins > module->header.insnum)
		fail(fmt("instrument %d does not exist (song has %d instruments)", ins, module->header.insnum));
	storeString(module->instr[ins - 1].name, sizeof(module->instr[ins - 1].name), name, 22);
	modified = true;
}

void SongModel::setKeymap(int ins, int smp, int fromNote, int toNote)
{
	if (ins < 1 || ins > module->header.insnum)
		fail(fmt("instrument %d does not exist (song has %d instruments)", ins, module->header.insnum));
	if (smp < 0 || smp >= SamplesPerInstrument)
		fail(fmt("sample must be between 0 and %d", SamplesPerInstrument - 1));
	if (fromNote < 1 || toNote > 96 || fromNote > toNote)
		fail("keymap note range must be within C-0..B-7 with from <= to");
	for (int n = fromNote; n <= toNote; n++)
		module->instr[ins - 1].snum[n - 1] = (mp_sword)((ins - 1) * SamplesPerInstrument + smp);
	modified = true;
}

void SongModel::setSampleName(int ins, int smp, const std::string& name)
{
	TXMSample& s = sampleRef(ins, smp);
	storeString(s.name, sizeof(s.name), name, 22);
	modified = true;
}

SampleInfo SongModel::loadSample(int ins, int smp, const std::string& file, int channel)
{
	if (ins < 1 || ins > MaxInstruments)
		fail(fmt("instrument must be between 1 and %d", (int)MaxInstruments));
	if (smp < 0 || smp >= SamplesPerInstrument)
		fail(fmt("sample must be between 0 and %d", SamplesPerInstrument - 1));
	if (!XMFile::exists(file.c_str()))
		fail("file not found: " + file);

	// grow instrument list if needed
	for (int i = module->header.insnum; i < ins; i++)
		initInstrument(i);
	if (ins > module->header.insnum)
		module->header.insnum = (mp_uword)ins;

	const int i = ins - 1;
	const int s = i * SamplesPerInstrument + smp;

	bool instrumentWasEmpty = true;
	for (int j = 0; j < SamplesPerInstrument; j++)
		if (j != smp && module->smp[i * SamplesPerInstrument + j].sample)
			instrumentWasEmpty = false;

	TXMSample backup = module->smp[s];

	std::string baseName = file;
	size_t slash = baseName.find_last_of("/\\");
	if (slash != std::string::npos)
		baseName = baseName.substr(slash + 1);

	// A RIFF (WAV) or FORM (AIFF/IFF) file that its real loader rejects must not
	// fall through to the raw loader, which would import header + data as 8 bit noise.
	char magic[4] = {0, 0, 0, 0};
	if (FILE* fp = fopen(file.c_str(), "rb"))
	{
		if (fread(magic, 1, 4, fp) != 4)
			memset(magic, 0, sizeof(magic));
		fclose(fp);
	}
	const bool container = memcmp(magic, "RIFF", 4) == 0 || memcmp(magic, "FORM", 4) == 0;

	SampleLoaderGeneric loader(file.c_str(), *module, !container);
	loader.setPreferredDefaultName(baseName.c_str());
	if (!loader.identifySample())
		fail(container ?
			"unsupported " + std::string(magic, 4) + " sample variant (supported: 8/16/24/32 bit PCM or 32 bit float, mono/stereo): " + file :
			"unsupported or unrecognized sample format: " + file);
	if (channel >= loader.getNumChannels())
		fail(fmt("sample file has %d channel(s); channel %d does not exist", (int)loader.getNumChannels(), channel));
	if (loader.loadSample(s, channel) != MP_OK)
		fail("failed to load sample: " + file);

	TXMSample& dst = module->smp[s];
	dst.flags = 3;
	dst.venvnum = backup.venvnum;
	dst.penvnum = backup.penvnum;
	dst.fenvnum = dst.vibenvnum = 0;
	dst.vibtype = backup.vibtype;
	dst.vibsweep = backup.vibsweep;
	dst.vibdepth = backup.vibdepth;
	dst.vibrate = backup.vibrate;
	dst.volfade = (s != i * SamplesPerInstrument && module->smp[i * SamplesPerInstrument].sample) ?
		module->smp[i * SamplesPerInstrument].volfade : 1024;

	TXMInstrument& instr = module->instr[i];
	instr.samp = SamplesPerInstrument;
	if (instrumentWasEmpty)
	{
		// only sample in this instrument: play it on every key
		for (int n = 0; n < 120; n++)
			instr.snum[n] = (mp_sword)s;
	}
	if (cleanString(instr.name, 22).empty())
		storeString(instr.name, sizeof(instr.name), cleanString(dst.name, 22), 22);

	module->postProcessSamples();
	modified = true;
	return getSample(ins, smp);
}

void SongModel::clearSample(int ins, int smp)
{
	TXMSample& s = sampleRef(ins, smp);
	if (s.sample)
		module->freeSampleMem((mp_ubyte*)s.sample);
	s.sample = NULL;
	s.samplen = s.loopstart = s.looplen = 0;
	s.type = 0;
	memset(s.name, 0, sizeof(s.name));
	module->postProcessSamples();
	modified = true;
}

int SongModel::estimateLengthSeconds()
{
	SongLengthEstimator estimator(module);
	return estimator.estimateSongLengthInSeconds();
}

long SongModel::renderWAV(const std::string& file, int fromOrder, int toOrder, int sampleRate)
{
	int last = module->header.ordnum - 1;
	if (toOrder < 0)
		toOrder = last;
	if (fromOrder < 0 || fromOrder > last || toOrder < fromOrder || toOrder > last)
		fail(fmt("order range must satisfy 0 <= from <= to <= %d", last));
	if (sampleRate < 8000 || sampleRate > 192000)
		fail("sample rate must be between 8000 and 192000");

	std::vector<pp_uint8> muting(module->header.channum, 0);

	ModuleServices services(*module);
	ModuleServices::WAVWriterParameters params;
	params.sampleRate = sampleRate;
	params.resamplerType = 4;
	params.mixerShift = 1;
	params.mixerVolume = 256;
	params.playMode = 0;
	params.fromOrder = fromOrder;
	params.toOrder = toOrder;
	params.muting = muting.data();

	PPSystemString out(file.c_str());
	pp_int32 res = services.exportToWAV(out, params);
	if (res < 0)
		fail(fmt("failed to render WAV to %s (error %d)", file.c_str(), (int)res));
	return res;
}
