/*
 *  tools/milkymcp/SongModel.h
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

// Headless song model for milkymcp.
//
// Wraps a milkyplay XModule and keeps it in the same in-memory layout the
// MilkyTracker GUI uses (16 sample slots per instrument, XM style patterns
// with two effect slots: slot 0 = volume column, slot 1 = effect column), so
// that songs written here load and play identically in the tracker.
//
// All errors are reported by throwing std::runtime_error with a message that
// is meant to be shown to the MCP client.

#ifndef MILKYMCP_SONGMODEL_H
#define MILKYMCP_SONGMODEL_H

#include <string>
#include <vector>

class XModule;
struct TXMPattern;
struct TXMSample;

// One pattern cell in FT2 terms (what the user sees in the tracker)
struct Cell
{
	int note;        // 0 = empty, 1..96 = C-0..B-7, 121 = key off
	int instrument;  // 0 = empty, 1..128
	int volume;      // FT2 volume column byte: 0 = empty, 0x10..0x50 = set volume, 0x60..0xFF = volume column commands
	int effect;      // FT2 effect number (0..35, base-36 digit), only meaningful when hasEffect
	int operand;     // 0..255
	bool hasEffect;

	Cell() : note(0), instrument(0), volume(0), effect(0), operand(0), hasEffect(false) {}
	bool isEmpty() const { return !note && !instrument && !volume && !hasEffect; }
};

namespace CellText
{
	enum { NoteOff = 121 };

	std::string formatNote(int note);
	std::string formatInstrument(int ins);
	std::string formatVolume(int vol);
	std::string formatEffect(const Cell& c);
	std::string formatCell(const Cell& c);   // "C-4 01 40 A0F"

	// parse single fields, return false on syntax error
	bool parseNote(const std::string& tok, int& note);
	bool parseInstrument(const std::string& tok, int& ins);
	bool parseVolume(const std::string& tok, int& vol);
	bool parseEffect(const std::string& tok, Cell& c);
	// parse a full cell "C-4 01 40 A0F" (missing trailing fields mean empty)
	bool parseCell(const std::string& text, Cell& c, std::string& error);
}

struct SampleInfo
{
	int index;           // 0..15 within instrument
	std::string name;
	unsigned length;     // in sample frames
	int bits;            // 8 or 16
	std::string loop;    // none, forward, pingpong
	unsigned loopStart;
	unsigned loopLength;
	int volume;          // 0..64
	int panning;         // 0..255
	int finetune;        // -128..127
	int relativeNote;    // -96..95
};

struct InstrumentInfo
{
	int index;           // 1-based like in the tracker
	std::string name;
	std::vector<SampleInfo> samples;
};

class SongModel
{
public:
	enum
	{
		MaxChannels = 32,
		MaxPatterns = 256,
		MaxOrders = 256,
		MaxRows = 256,
		MaxInstruments = 128,
		SamplesPerInstrument = 16,
		DefaultRows = 64
	};

	SongModel();
	~SongModel();

	// --- song level -------------------------------------------------------
	void newSong(int channels);
	void open(const std::string& path);
	// format: "xm", "mod" or "" (derive from extension / original format)
	// returns the format that was written; fills warning for MOD incompatibilities
	std::string save(const std::string& path, const std::string& format, std::string& warning);

	const std::string& getPath() const { return path; }
	bool isModified() const { return modified; }
	std::string getOriginalFormat() const { return originalFormat; }

	std::string getTitle() const;
	void setTitle(const std::string& title);
	int getChannels() const;
	void setChannels(int channels);
	int getBPM() const;
	void setBPM(int bpm);
	int getSpeed() const;
	void setSpeed(int speed);
	int getRestart() const;
	void setRestart(int restart);
	int getMainVolume() const;   // 0..255
	void setMainVolume(int vol);
	bool usesLinearFrequencies() const;
	void setLinearFrequencies(bool linear);

	// --- orders -----------------------------------------------------------
	std::vector<int> getOrders() const;
	// pattern indices that don't exist yet are created empty
	void setOrders(const std::vector<int>& orders);

	// --- patterns ---------------------------------------------------------
	int getNumPatterns() const;
	int getPatternRows(int pattern) const;
	int newPattern(int rows, int copyFrom);
	void resizePattern(int pattern, int rows);
	void clearPattern(int pattern, int rowStart, int rowEnd, int chStart, int chEnd);
	Cell getCell(int pattern, int row, int channel) const;
	void setCell(int pattern, int row, int channel, const Cell& cell);
	// transpose notes by semitones; returns number of notes changed (out of range notes are left alone)
	int transpose(int pattern, int semitones, int rowStart, int rowEnd, int chStart, int chEnd, int onlyInstrument);

	// --- instruments / samples -------------------------------------------
	int getNumInstruments() const;
	InstrumentInfo getInstrument(int ins) const;   // ins is 1-based
	bool instrumentIsUsed(int ins) const;
	void setInstrumentName(int ins, const std::string& name);
	// map notes fromNote..toNote (1..96) of instrument ins to sample smp
	void setKeymap(int ins, int smp, int fromNote, int toNote);
	// channel: -1 mixes stereo to mono, 0 = left, 1 = right
	SampleInfo loadSample(int ins, int smp, const std::string& file, int channel);
	void clearSample(int ins, int smp);
	TXMSample& sampleRef(int ins, int smp);
	void sampleChanged();
	void setSampleName(int ins, int smp, const std::string& name);
	SampleInfo getSample(int ins, int smp) const;

	// --- rendering --------------------------------------------------------
	int estimateLengthSeconds();
	// returns number of rendered sample frames
	long renderWAV(const std::string& file, int fromOrder, int toOrder, int sampleRate);

	void touch() { modified = true; }

private:
	XModule* module;
	std::string path;
	std::string originalFormat;
	bool modified;

	void normalizeInstruments();
	void initInstrument(int i);
	void ensurePatternLayout(int pattern);
	void allocatePattern(int pattern, int rows);
	TXMPattern& checkedPattern(int pattern) const;
	void checkCell(int pattern, int row, int channel) const;
	const TXMSample& sampleConst(int ins, int smp) const;
};

#endif
