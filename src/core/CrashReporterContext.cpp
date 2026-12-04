/*
 * CrashReporterContext.cpp - a crash report's text, read back as structured data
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

#include "CrashReporterContext.h"

#include <cstddef>

#include "CrashReporter.h"
#include "CrashReporterModules.h"

namespace lmms::crashreporter
{

namespace
{

constexpr const char* kReportHeader = "Zene Studio crash report v1";

bool startsWith(const std::string& text, const char* prefix)
{
	return text.compare(0, std::string(prefix).size(), prefix) == 0;
}

int digitValue(char c, int base)
{
	int value = -1;
	if (c >= '0' && c <= '9') { value = c - '0'; }
	else if (c >= 'a' && c <= 'f') { value = c - 'a' + 10; }
	return value < base ? value : -1;
}

//! The whole of \p text as an unsigned number in \p base ("0x" allowed for 16).
//! Empty text, a stray character or a value past 64 bits is not a number.
bool parseNumber(const std::string& text, int base, unsigned long long& out)
{
	std::size_t at = (base == 16 && startsWith(text, "0x")) ? 2 : 0;
	if (at >= text.size()) { return false; }
	unsigned long long value = 0;
	for (; at < text.size(); ++at)
	{
		const int digit = digitValue(text[at], base);
		if (digit < 0 || value > (~0ULL - static_cast<unsigned long long>(digit)) / static_cast<unsigned long long>(base))
		{
			return false;
		}
		value = value * static_cast<unsigned long long>(base) + static_cast<unsigned long long>(digit);
	}
	out = value;
	return true;
}

struct NumberField
{
	const char* key;
	unsigned long long ReportContext::*member;
	int base;
};

struct TextField
{
	const char* key;
	std::string ReportContext::*member;
};

const NumberField kNumberFields[] = {
	{"fault_addr", &ReportContext::faultAddress, 16},
	{"pc", &ReportContext::programCounter, 16},
	{"thread", &ReportContext::threadId, 10},
	{"pid", &ReportContext::processId, 10},
	{"time_unix", &ReportContext::unixTime, 10},
};

const TextField kTextFields[] = {
	{"version", &ReportContext::version},
	{"platform", &ReportContext::platform},
	{"compiler", &ReportContext::compiler},
	{"project", &ReportContext::project},
};

//! "SIGSEGV(11)": the name before the parenthesis and the number inside it.
void applySignal(ReportContext& context, const std::string& value)
{
	const std::size_t open = value.find('(');
	const std::size_t close = value.rfind(')');
	context.signalName = value.substr(0, open);
	unsigned long long number = 0;
	if (open != std::string::npos && close != std::string::npos && close > open + 1
		&& parseNumber(value.substr(open + 1, close - open - 1), 10, number))
	{
		context.signal = static_cast<int>(number);
	}
}

void applyKeyValue(ReportContext& context, const std::string& key, const std::string& value)
{
	if (key == "signal") { applySignal(context, value); return; }
	for (const NumberField& field : kNumberFields)
	{
		unsigned long long number = 0;
		if (key == field.key && parseNumber(value, field.base, number)) { context.*(field.member) = number; }
	}
	for (const TextField& field : kTextFields)
	{
		if (key == field.key) { context.*(field.member) = value; }
	}
}

//! "[<i>]=<rest>" after a "frame"/"module" prefix: the index and the text after "]=".
bool splitIndexed(const std::string& line, const char* prefix, int& index, std::string& rest)
{
	if (!startsWith(line, prefix)) { return false; }
	const std::size_t open = std::string(prefix).size();
	const std::size_t close = line.find("]=", open);
	unsigned long long number = 0;
	if (close == std::string::npos || !parseNumber(line.substr(open, close - open), 10, number)) { return false; }
	index = static_cast<int>(number);
	rest = line.substr(close + 2);
	return true;
}

//! The first space-separated token of \p text, which is removed from it.
std::string takeToken(std::string& text)
{
	const std::size_t space = text.find(' ');
	std::string token = text.substr(0, space);
	text = space == std::string::npos ? std::string() : text.substr(space + 1);
	return token;
}

//! "0x<start> 0x<end> 0x<bias> <path>"
bool parseModuleRow(std::string rest, ReportModule& out)
{
	if (!parseNumber(takeToken(rest), 16, out.start) || !parseNumber(takeToken(rest), 16, out.end)
		|| !parseNumber(takeToken(rest), 16, out.bias)) { return false; }
	out.path = rest;
	return !out.path.empty() && out.end > out.start;
}

//! "0x<addr>" optionally followed by the resolution pass's annotation.
bool parseFrameRow(int index, std::string rest, ReportFrame& out)
{
	out.index = index;
	return parseNumber(takeToken(rest), 16, out.address);
}

//! The file name of a report path with anything unprintable replaced, because
//! the report is a file anyone can edit.
std::string moduleName(const std::string& path)
{
	const std::size_t slash = path.rfind('/');
	std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
	for (char& c : name)
	{
		if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) == 0x7f) { c = '?'; }
	}
	return name;
}

void attribute(ReportFrame& frame, const std::vector<ReportModule>& modules)
{
	const unsigned long long probe = moduleProbeAddress(frame.address, frame.index);
	for (const ReportModule& module : modules)
	{
		if (probe < module.start || probe >= module.end) { continue; }
		frame.attributed = true;
		frame.module = moduleName(module.path);
		frame.modulePath = module.path;
		frame.offset = frame.address - module.bias;
		return;
	}
}

//! One complete line after the header.
void applyLine(ReportContext& context, const std::string& line)
{
	int index = 0;
	std::string rest;
	if (splitIndexed(line, "frame[", index, rest))
	{
		ReportFrame frame;
		if (static_cast<int>(context.frames.size()) < kMaxCrashFrames && parseFrameRow(index, rest, frame))
		{
			context.frames.push_back(frame);
		}
		return;
	}
	if (splitIndexed(line, "module[", index, rest))
	{
		ReportModule module;
		if (static_cast<int>(context.modules.size()) < kMaxReportModules && parseModuleRow(rest, module))
		{
			context.modules.push_back(module);
		}
		return;
	}
	if (startsWith(line, "resolution=")) { context.resolved = true; return; }
	const std::size_t equals = line.find('=');
	if (equals != std::string::npos) { applyKeyValue(context, line.substr(0, equals), line.substr(equals + 1)); }
}

} // namespace

ReportContext parseReportContext(const std::string& report)
{
	ReportContext context;
	std::size_t from = 0;
	bool first = true;
	for (std::size_t newline = report.find('\n'); newline != std::string::npos; newline = report.find('\n', from))
	{
		const std::string line = report.substr(from, newline - from);
		from = newline + 1;
		if (first)
		{
			if (line != kReportHeader) { return ReportContext(); }
			context.parsed = true;
			first = false;
			continue;
		}
		applyLine(context, line);
	}
	for (ReportFrame& frame : context.frames) { attribute(frame, context.modules); }
	return context;
}

} // namespace lmms::crashreporter
