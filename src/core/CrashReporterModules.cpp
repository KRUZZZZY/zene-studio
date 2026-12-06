/*
 * CrashReporterModules.cpp - module attribution for the crash report's frames
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of Zene Studio (an LMMS-derived product); it is derived
 * from LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 */

// See include/CrashReporterModules.h for the three-step design. This file holds
// all three steps; only appendModules() runs in the signal handler, and it is
// raw loads, integer compares and the capped appenders.

#if defined(__APPLE__) && !defined(_XOPEN_SOURCE)
	#define _XOPEN_SOURCE 700
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
	#define _DARWIN_C_SOURCE
#endif

#include "CrashReporterModules.h"

#include "CrashReporter.h"
#include "CrashReporterFormat.h"

#include "lmmsconfig.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#ifndef LMMS_BUILD_WIN32
#include <errno.h>
#include <fcntl.h>
#include <sys/types.h>
#include <unistd.h>
#if defined(__linux__)
#include <link.h>
#elif defined(__APPLE__) && defined(__LP64__)
#include <mach-o/dyld.h>
#include <mach-o/getsect.h>
#include <mach-o/loader.h>
#endif
#endif // LMMS_BUILD_WIN32

namespace lmms::crashreporter
{

namespace
{

// ---------------------------------------------------------------------------
// the table: written outside signals, read by the handler
// ---------------------------------------------------------------------------

struct ModuleRecord
{
	unsigned long long start;
	unsigned long long end;
	unsigned long long bias;
	char path[kModulePathBytes];
};

struct ModuleTable
{
	int count;
	ModuleRecord entries[kMaxLoadedModules];
};

#ifndef LMMS_BUILD_WIN32

// Two tables: the writer fills the one the handler is not reading and then
// publishes it with a release store, so a crash during a refresh sees a whole
// table. (A second refresh that begins while a handler is still reading the old
// one could tear it; the handler clamps every index and bounds every string read,
// so that costs a wrong row, never an out-of-range access.)
ModuleTable s_tables[2];
std::atomic<int> s_activeTable{0};
std::mutex s_recordMutex;

static_assert(std::atomic<int>::is_always_lock_free);

// Keeps the tail of \p source: "...<last bytes>" when it does not fit.
void storePath(char* dest, const char* source)
{
	const std::size_t length = std::strlen(source);
	if (length < static_cast<std::size_t>(kModulePathBytes))
	{
		std::memcpy(dest, source, length + 1);
		return;
	}
	std::memcpy(dest, "...", 3);
	std::memcpy(dest + 3, source + length - (kModulePathBytes - 4), kModulePathBytes - 4);
	dest[kModulePathBytes - 1] = '\0';
}

bool addRecord(ModuleTable& table, unsigned long long start, unsigned long long end,
	unsigned long long bias, const char* path)
{
	if (table.count >= kMaxLoadedModules || end <= start) { return false; }
	ModuleRecord& record = table.entries[table.count];
	record.start = start;
	record.end = end;
	record.bias = bias;
	storePath(record.path, path);
	++table.count;
	return true;
}

#if defined(__linux__)

// The main program has an empty dlpi_name; /proc/self/exe names it.
const char* objectName(const struct dl_phdr_info* info, char* scratch, std::size_t scratchBytes)
{
	if (info->dlpi_name != nullptr && info->dlpi_name[0] != '\0') { return info->dlpi_name; }
	const ssize_t n = ::readlink("/proc/self/exe", scratch, scratchBytes - 1);
	if (n <= 0) { return "(executable)"; }
	scratch[n] = '\0';
	return scratch;
}

// The executable PT_LOAD span of one object, as an absolute address range.
bool executableSpan(const struct dl_phdr_info* info, unsigned long long& low, unsigned long long& high)
{
	low = ~0ULL;
	high = 0;
	for (int i = 0; i < info->dlpi_phnum; ++i)
	{
		const ElfW(Phdr)& header = info->dlpi_phdr[i];
		if (header.p_type != PT_LOAD || (header.p_flags & PF_X) == 0) { continue; }
		const unsigned long long start = static_cast<unsigned long long>(info->dlpi_addr)
			+ static_cast<unsigned long long>(header.p_vaddr);
		const unsigned long long end = start + static_cast<unsigned long long>(header.p_memsz);
		if (start < low) { low = start; }
		if (end > high) { high = end; }
	}
	return high > low;
}

int collectObject(struct dl_phdr_info* info, std::size_t, void* data)
{
	auto* table = static_cast<ModuleTable*>(data);
	unsigned long long low = 0;
	unsigned long long high = 0;
	if (!executableSpan(info, low, high)) { return 0; }
	char scratch[kModulePathBytes * 4];
	const char* name = objectName(info, scratch, sizeof(scratch));
	const bool kept = addRecord(*table, low, high,
		static_cast<unsigned long long>(info->dlpi_addr), name);
	return kept ? 0 : 1;
}

void collectModules(ModuleTable& table)
{
	::dl_iterate_phdr(&collectObject, &table);
}

#elif defined(__APPLE__) && defined(__LP64__)

void collectModules(ModuleTable& table)
{
	const std::uint32_t images = _dyld_image_count();
	for (std::uint32_t i = 0; i < images; ++i)
	{
		const auto* header = reinterpret_cast<const struct mach_header_64*>(_dyld_get_image_header(i));
		const char* name = _dyld_get_image_name(i);
		if (header == nullptr || name == nullptr) { continue; }
		unsigned long size = 0;
		const std::uint8_t* text = ::getsegmentdata(header, "__TEXT", &size);
		if (text == nullptr) { continue; }
		const auto start = static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(text));
		const auto bias = static_cast<unsigned long long>(_dyld_get_image_vmaddr_slide(i));
		if (!addRecord(table, start, start + size, bias, name)) { break; }
	}
}

#else

void collectModules(ModuleTable&) {}

#endif

// ---------------------------------------------------------------------------
// the handler's half
// ---------------------------------------------------------------------------

int findModule(const ModuleTable& table, unsigned long long address)
{
	int count = table.count;
	if (count > kMaxLoadedModules) { count = kMaxLoadedModules; }
	for (int i = 0; i < count; ++i)
	{
		if (address >= table.entries[i].start && address < table.entries[i].end) { return i; }
	}
	return -1;
}

bool alreadyChosen(const int* chosen, int chosenCount, int index)
{
	for (int i = 0; i < chosenCount; ++i)
	{
		if (chosen[i] == index) { return true; }
	}
	return false;
}

// The distinct table rows the frames land in, in frame order, at most
// kMaxReportModules of them.
int chooseModules(const ModuleTable& table, const unsigned long long* frames, int count, int* chosen)
{
	int chosenCount = 0;
	for (int f = 0; f < count && chosenCount < kMaxReportModules; ++f)
	{
		const int index = findModule(table, moduleProbeAddress(frames[f], f));
		if (index >= 0 && !alreadyChosen(chosen, chosenCount, index)) { chosen[chosenCount++] = index; }
	}
	return chosenCount;
}

unsigned long appendModuleRow(char* buf, unsigned long cap, unsigned long pos, int row, const ModuleRecord& record)
{
	pos = appendStr(buf, cap, pos, "module[");
	pos = appendUInt(buf, cap, pos, static_cast<unsigned long long>(row));
	pos = appendStr(buf, cap, pos, "]=");
	pos = appendHex(buf, cap, pos, record.start);
	pos = appendStr(buf, cap, pos, " ");
	pos = appendHex(buf, cap, pos, record.end);
	pos = appendStr(buf, cap, pos, " ");
	pos = appendHex(buf, cap, pos, record.bias);
	pos = appendStr(buf, cap, pos, " ");
	pos = appendCapped(buf, cap, pos, record.path, kModulePathBytes);
	return appendStr(buf, cap, pos, "\n");
}

#endif // LMMS_BUILD_WIN32

// ---------------------------------------------------------------------------
// the post-processing half: text in, text out
// ---------------------------------------------------------------------------

struct ParsedModule
{
	unsigned long long start = 0;
	unsigned long long end = 0;
	unsigned long long bias = 0;
	std::string path;
};

bool startsWith(const std::string& line, const char* prefix)
{
	return line.compare(0, std::strlen(prefix), prefix) == 0;
}

int hexDigitValue(char c)
{
	if (c >= '0' && c <= '9') { return c - '0'; }
	if (c >= 'a' && c <= 'f') { return c - 'a' + 10; }
	return -1;
}

// "0x<hex>" at \p at, 1-16 digits; advances \p at past them.
bool parseHex(const std::string& line, std::size_t& at, unsigned long long& value)
{
	if (line.compare(at, 2, "0x") != 0) { return false; }
	std::size_t i = at + 2;
	value = 0;
	int digits = 0;
	for (; i < line.size() && hexDigitValue(line[i]) >= 0; ++i, ++digits)
	{
		value = (value << 4) | static_cast<unsigned long long>(hexDigitValue(line[i]));
		if (digits >= 16) { return false; }
	}
	if (digits == 0) { return false; }
	at = i;
	return true;
}

bool skipSpace(const std::string& line, std::size_t& at)
{
	if (at >= line.size() || line[at] != ' ') { return false; }
	++at;
	return true;
}

// A hex number followed by the one space that separates it from the next field.
bool parseHexField(const std::string& line, std::size_t& at, unsigned long long& value)
{
	return parseHex(line, at, value) && skipSpace(line, at);
}

// "module[<j>]=0x<start> 0x<end> 0x<bias> <path>"
bool parseModuleLine(const std::string& line, ParsedModule& out)
{
	if (!startsWith(line, "module[")) { return false; }
	const std::size_t close = line.find("]=");
	if (close == std::string::npos) { return false; }
	std::size_t at = close + 2;
	if (!parseHexField(line, at, out.start) || !parseHexField(line, at, out.end)
		|| !parseHexField(line, at, out.bias)) { return false; }
	out.path = line.substr(at);
	return !out.path.empty() && out.end > out.start;
}

// "frame[<i>]=0x<addr>" and nothing after the address; the index is returned as text.
bool parseFrameLine(const std::string& line, std::string& index, unsigned long long& address)
{
	if (!startsWith(line, "frame[")) { return false; }
	const std::size_t close = line.find("]=");
	if (close == std::string::npos) { return false; }
	index = line.substr(6, close - 6);
	std::size_t at = close + 2;
	return parseHex(line, at, address) && at == line.size();
}

// The file name part of a report path, with anything unprintable replaced: the
// report is a file anyone can edit, so its text is not trusted.
std::string displayName(const std::string& path)
{
	const std::size_t slash = path.rfind('/');
	std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
	if (name.size() > 63) { name.resize(63); }
	for (char& c : name)
	{
		if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) == 0x7f) { c = '?'; }
	}
	return name.empty() ? std::string("(unnamed)") : name;
}

std::string hexText(unsigned long long value)
{
	char text[24];
	std::snprintf(text, sizeof(text), "0x%llx", value);
	return text;
}

const ParsedModule* coveringModule(const std::vector<ParsedModule>& modules, unsigned long long address)
{
	for (const ParsedModule& module : modules)
	{
		if (address >= module.start && address < module.end) { return &module; }
	}
	return nullptr;
}

struct ReportLines
{
	std::vector<std::string> lines;
	// How many of them ended in a newline. Only those are believed: the last
	// one may have been cut by the byte cap.
	std::size_t complete = 0;
	bool endsWithNewline = true;
};

ReportLines splitReport(const std::string& report)
{
	ReportLines split;
	std::size_t from = 0;
	while (from < report.size())
	{
		const std::size_t newline = report.find('\n', from);
		if (newline == std::string::npos)
		{
			split.lines.push_back(report.substr(from));
			split.endsWithNewline = false;
			break;
		}
		split.lines.push_back(report.substr(from, newline - from));
		from = newline + 1;
	}
	split.complete = split.endsWithNewline ? split.lines.size() : split.lines.size() - 1;
	return split;
}

struct ReportScan
{
	bool hasModuleCount = false;
	bool hasFrames = false;
	bool resolved = false;
	std::vector<ParsedModule> modules;
};

// Reads only the complete lines; a cut last line is passed through untouched.
ReportScan scanReport(const ReportLines& split)
{
	ReportScan scan;
	for (std::size_t i = 0; i < split.complete; ++i)
	{
		const std::string& line = split.lines[i];
		ParsedModule module;
		std::string index;
		unsigned long long address = 0;
		if (startsWith(line, "modules=")) { scan.hasModuleCount = true; }
		else if (startsWith(line, "resolution=")) { scan.resolved = true; }
		else if (parseFrameLine(line, index, address)) { scan.hasFrames = true; }
		else if (parseModuleLine(line, module)) { scan.modules.push_back(module); }
	}
	return scan;
}

std::string annotateFrame(const std::string& line, const std::string& index, unsigned long long address,
	const std::vector<ParsedModule>& modules, int& resolvedCount, int& unresolvedCount)
{
	const int slot = std::atoi(index.c_str());
	const ParsedModule* module = coveringModule(modules, moduleProbeAddress(address, slot));
	if (module == nullptr)
	{
		++unresolvedCount;
		return line + " unresolved";
	}
	++resolvedCount;
	return line + " " + displayName(module->path) + "+" + hexText(address - module->bias);
}

std::string rewriteReport(const ReportLines& split, const ReportScan& scan)
{
	std::string out;
	int resolvedCount = 0;
	int unresolvedCount = 0;
	for (std::size_t i = 0; i < split.lines.size(); ++i)
	{
		std::string index;
		unsigned long long address = 0;
		const bool isFrame = i < split.complete && parseFrameLine(split.lines[i], index, address);
		out += isFrame
			? annotateFrame(split.lines[i], index, address, scan.modules, resolvedCount, unresolvedCount)
			: split.lines[i];
		out += '\n';
	}
	out += "resolution=v1\nframes_resolved=" + std::to_string(resolvedCount)
		+ "\nframes_unresolved=" + std::to_string(unresolvedCount) + "\n";
	return out;
}

#ifndef LMMS_BUILD_WIN32

bool readSmallFile(const std::string& path, unsigned long limit, std::string& out)
{
	const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0) { return false; }
	char chunk[512];
	out.clear();
	for (;;)
	{
		const ssize_t n = ::read(fd, chunk, sizeof(chunk));
		if (n < 0 && errno == EINTR) { continue; }
		if (n <= 0) { break; }
		out.append(chunk, static_cast<std::size_t>(n));
		if (out.size() > limit) { break; }
	}
	::close(fd);
	return out.size() <= limit;
}

// A temporary file and a rename: a failed write leaves the original report.
bool replaceFile(const std::string& path, const std::string& contents)
{
	const std::string temporary = path + ".tmp";
	::unlink(temporary.c_str());
	const int fd = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0644);
	if (fd < 0) { return false; }
	std::size_t written = 0;
	while (written < contents.size())
	{
		const ssize_t n = ::write(fd, contents.data() + written, contents.size() - written);
		if (n < 0 && errno == EINTR) { continue; }
		if (n <= 0) { break; }
		written += static_cast<std::size_t>(n);
	}
	const bool complete = written == contents.size();
	::close(fd);
	if (!complete || ::rename(temporary.c_str(), path.c_str()) != 0)
	{
		::unlink(temporary.c_str());
		return false;
	}
	return true;
}

#endif // LMMS_BUILD_WIN32

} // namespace

unsigned long long moduleProbeAddress(unsigned long long frameAddress, int frameIndex)
{
	return (frameIndex > 0 && frameAddress > 0) ? frameAddress - 1 : frameAddress;
}

std::string resolveReportText(const std::string& report)
{
	if (report.empty() || report.size() > kMaxResolvableReportBytes) { return report; }
	const ReportLines split = splitReport(report);
	const ReportScan scan = scanReport(split);
	if (!scan.hasFrames || !scan.hasModuleCount || scan.resolved) { return report; }
	return rewriteReport(split, scan);
}

#ifndef LMMS_BUILD_WIN32

int recordLoadedModules()
{
	const std::lock_guard<std::mutex> lock(s_recordMutex);
	const int next = 1 - s_activeTable.load(std::memory_order_relaxed);
	ModuleTable& table = s_tables[next];
	table.count = 0;
	collectModules(table);
	s_activeTable.store(next, std::memory_order_release);
	return table.count;
}

unsigned long appendModules(char* buf, unsigned long cap, unsigned long pos,
	const unsigned long long* frames, int count)
{
	if (count <= 0) { return pos; }
	const ModuleTable& table = s_tables[s_activeTable.load(std::memory_order_acquire)];
	int chosen[kMaxReportModules];
	const int chosenCount = chooseModules(table, frames, count, chosen);
	pos = appendStr(buf, cap, pos, "modules=");
	pos = appendUInt(buf, cap, pos, static_cast<unsigned long long>(chosenCount));
	pos = appendStr(buf, cap, pos, "\n");
	for (int row = 0; row < chosenCount; ++row)
	{
		pos = appendModuleRow(buf, cap, pos, row, table.entries[chosen[row]]);
	}
	return pos;
}

bool resolvePendingReport()
{
	const std::string path = pendingReportPath();
	std::string text;
	if (path.empty() || !readSmallFile(path, kMaxResolvableReportBytes, text)) { return false; }
	const std::string resolved = resolveReportText(text);
	return resolved != text && replaceFile(path, resolved);
}

#else // LMMS_BUILD_WIN32

// Windows installs no reporter, so there is nothing to record, append or rewrite.
int recordLoadedModules() { return 0; }
unsigned long appendModules(char*, unsigned long, unsigned long pos, const unsigned long long*, int) { return pos; }
bool resolvePendingReport() { return false; }

#endif // LMMS_BUILD_WIN32

} // namespace lmms::crashreporter
