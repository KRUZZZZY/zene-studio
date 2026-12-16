/*
 * ControlProjectAssetsRelink.cpp - the WRITE half of feature row 38: point a
 *                                   project's references at the file that was
 *                                   found. The READ half (scan, hash, digest)
 *                                   is ControlProjectAssets.cpp.
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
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

/*
 * WHAT A RELINK IS, AND WHAT IT IS NOT
 *
 * It is ONE attribute's value, on the elements that were already wrong, changed
 * to the value this product would have written had the sample been picked from
 * the browser: PathUtil::toShortestRelative, the same call SampleBuffer::fromFile
 * stores with. Nothing else in the document moves - not the root's name, not the
 * creator attributes, not one other element - because the diff a user reads in
 * git is the point of a file-level repair (GIT-FRIENDLY-MMPZ.md).
 *
 * It is NOT the portable bundle. Copying the media beside the project and
 * rewriting every reference to the copy is Bar 3 and is deliberately absent: no
 * verb in this group copies a file, creates a directory or writes anything
 * except the one project file it was given. That limit is in
 * docs/KNOWN-LIMITATIONS.md and the release notes.
 *
 * REVERSIBILITY (SPEC A16). The project file is outside the project's own
 * journal, so the inverse is a RECORDED ACTION, the shape chain.save and
 * mastering.run use for their file writes: the command layer captures the
 * file's previous bytes BEFORE the rewrite and records a step that writes them
 * back. The engine half here only rewrites; it never records - the
 * transaction is the command's (src/core/ControlCommandsProjectArchive.cpp).
 */

#include "ControlProjectAssets.h"

#include <QDir>
#include <QFileInfo>

#include "BounceInPlace.h" // sha256OfFile
#include "ControlDeviceSupport.h" // controlWriteFileBytes / controlSha256OfBytes
#include "ControlProjectAssetsShared.h"

namespace lmms
{
namespace control
{

using namespace projectassets;

namespace
{

//! The value as something an absolute path can be compared with.
QString forwardPath(const QString& value)
{
	return QDir::cleanPath(QString(value).replace(QLatin1Char('\\'), QLatin1Char('/')));
}

/*! Resolves `to` and, when the caller passed `expect_sha256`, refuses unless
 *  the file really is that media. The check happens BEFORE the document is
 *  read, so a refusal writes nothing and leaves no undo step behind.
 *
 *  `to`'s emptiness is checked by controlRelinkAddressOk() - one place for both
 *  addresses, because the command layer runs the same check before it reads the
 *  project file for the recorded inverse. */
bool resolveRelinkTarget(const QString& to, const QString& expectSha256, QString* target,
	ControlResult* error)
{
	const QFileInfo info(to);
	if (!info.exists() || !info.isFile())
	{
		*error = ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("no such file to relink to: %1").arg(to));
		return false;
	}
	*target = QDir::cleanPath(info.absoluteFilePath());
	if (expectSha256.isEmpty()) { return true; }

	// Streamed (BounceInPlace::sha256OfFile reads through the device), so a large
	// target is hashed in bounded memory rather than read whole.
	const QString found = BounceInPlace::sha256OfFile(*target);
	if (found.isEmpty())
	{
		*error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("cannot read %1 to check its hash").arg(*target));
		return false;
	}
	if (found.compare(expectSha256, Qt::CaseInsensitive) == 0) { return true; }
	*error = ControlResult::failure(ControlErrorKind::Refused,
		QStringLiteral("%1 hashes to %2, not to the expected %3: it is not the media this "
			"reference names, so nothing was rewritten").arg(*target, found, expectSha256));
	return false;
}

//! True when this element's reference is the one the caller means: by the value
//! as stored, or by the path that value resolves to.
bool matchesFrom(const QDomElement& element, const AssetElement& spec,
	const QString& projectDir, const QString& from, const QString& fromForward)
{
	ProjectAssetReference ref;
	fillReference(element, spec, -1, projectDir, &ref);
	return ref.raw == from || (ref.resolved && ref.path == fromForward);
}

/*! How many references the document carries, counted exactly as the scan
 *  counts them (ControlProjectAssets.cpp's collectReferences: a matching
 *  asset element with a non-empty path attribute), stopping past the cap.
 *  One definition of "reference" for both halves, so a project the scan
 *  refuses cannot be relinked instead. */
int countReferences(const QDomElement& parent, const QString& parentChain)
{
	int count = 0;
	for (QDomElement element = parent.firstChildElement(); !element.isNull();
		element = element.nextSiblingElement())
	{
		if (count > MaxProjectAssetReferences) { return count; }
		const QString tag = element.tagName();
		for (const AssetElement& spec : kAssetElements)
		{
			if (!elementMatches(spec, tag, parentChain)) { continue; }
			if (!element.hasAttribute(QLatin1String(spec.attribute))) { continue; }
			if (element.attribute(QLatin1String(spec.attribute)).isEmpty()) { continue; }
			++count;
		}
		const QString chain = parentChain.isEmpty() ? tag : parentChain + QLatin1Char('/') + tag;
		count += countReferences(element, chain);
	}
	return count;
}

//! Enforce the scan's reference limit before rewriting anything, even for a dry run.
bool readRelinkDocument(const QString& projectPath, QDomDocument* document, QString* format,
	ControlResult* error)
{
	if (!readProjectDocument(projectPath, document, format, error)) { return false; }
	if (countReferences(document->documentElement(), QString()) > MaxProjectAssetReferences)
	{
		*error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("%1 carries more than %2 file references, the most this verb reports "
				"in one answer; nothing was rewritten")
				.arg(projectPath).arg(MaxProjectAssetReferences));
		return false;
	}
	return true;
}

/*! The rewrite walk: every reference that is the one the caller named gets
 *  \a stored written into its attribute. Everything else is left as read. */
void collectReferencesAndRewrite(const QDomElement& parent, const QString& parentChain,
	const QString& projectDir, const QString& from, const QString& fromForward,
	const QString& stored, ProjectAssetRelink* out)
{
	for (QDomElement element = parent.firstChildElement(); !element.isNull();
		element = element.nextSiblingElement())
	{
		const QString tag = element.tagName();
		for (const AssetElement& spec : kAssetElements)
		{
			if (!elementMatches(spec, tag, parentChain)) { continue; }
			if (!element.hasAttribute(QLatin1String(spec.attribute))) { continue; }
			if (element.attribute(QLatin1String(spec.attribute)).isEmpty()) { continue; }
			if (!matchesFrom(element, spec, projectDir, from, fromForward)) { continue; }
			const QString previous = element.attribute(QLatin1String(spec.attribute));
			element.setAttribute(QLatin1String(spec.attribute), stored);
			out->before.append(previous);
			out->after.append(stored);
			++out->replaced;
		}
		const QString chain = parentChain.isEmpty() ? tag : parentChain + QLatin1Char('/') + tag;
		collectReferencesAndRewrite(element, chain, projectDir, from, fromForward, stored, out);
	}
}

/*! Refuses a relink whose rewritten document would pass the bound the read half
 *  refuses at (documentSizeCap(): the file on disk, and for a .mmpz the expanded
 *  size it declares and actually inflates to - readProjectDocument,
 *  ControlProjectAssetsDocument.cpp). \a aspect names the size that would pass
 *  ("an expanded document", "a stored file", ...). The produced bytes and their
 *  hash are cleared, so a refusal never hands back a document to write. */
bool refuseRelinkOverCap(const QString& projectPath, qint64 producedBytes, const QString& aspect,
	ProjectAssetRelink* out, ControlResult* error)
{
	out->bytes.clear();
	out->sha256.clear();
	*error = ControlResult::failure(ControlErrorKind::Refused,
		QStringLiteral("relinking %1 would produce %2 of %3 bytes, over the %4-byte limit "
			"this verb reads; the rewritten project was not written and %1 is unchanged")
			.arg(projectPath, aspect).arg(producedBytes).arg(documentSizeCap()));
	return false;
}

//! Writes the rewritten document, or (dry run) reports it without writing.
bool commitRelink(const QString& projectPath, bool dryRun, ProjectAssetRelink* out,
	ControlResult* error)
{
	if (dryRun) { return true; }
	if (!controlWriteFileBytes(projectPath, out->bytes, true, error)) { return false; }
	out->path = projectPath;
	return true;
}

} // namespace

bool controlRelinkAddressOk(const QString& from, const QString& to, ControlResult* error)
{
	if (from.isEmpty())
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'from' is the reference to point at a new file: it is the value "
				"project.missing_assets reported in 'raw' (or the path it resolved to), and it "
				"cannot be empty"));
		return false;
	}
	if (to.isEmpty())
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'to' is the file the reference should point at; it cannot be "
				"empty"));
		return false;
	}
	return true;
}

bool controlRelinkProjectAsset(const QString& projectPath, const QString& from, const QString& to,
	const QString& expectSha256, bool dryRun, ProjectAssetRelink* out, ControlResult* error,
	const QString& storedValue)
{
	out->replaced = 0;
	out->before.clear();
	out->after.clear();
	out->path.clear();
	out->sha256.clear();
	out->bytes.clear();

	if (!controlRelinkAddressOk(from, to, error)) { return false; }
	QString target;
	if (!resolveRelinkTarget(to, expectSha256, &target, error)) { return false; }

	QDomDocument document;
	QString format;
	if (!readRelinkDocument(projectPath, &document, &format, error)) { return false; }

	const QString projectDir = QFileInfo(projectPath).absolutePath();
	collectReferencesAndRewrite(document.documentElement(), QString(), projectDir, from,
		forwardPath(from), storedValue.isEmpty() ? controlProjectAssetStoredPath(target) : storedValue, out);
	if (out->replaced == 0)
	{
		*error = ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("%1 references no '%2': nothing in the file matches that value, as "
				"stored or as resolved").arg(projectPath, from));
		return false;
	}

	// The rewritten document must stay inside the bound the read half refuses at.
	// Re-serialising a compact near-cap project pretty-prints it, and the stored
	// value can be wider than the raw it replaces, so a readable input can
	// rewrite over the cap; writing that would leave a project this verb itself
	// refuses to open again. Refused before the write - in a dry run too, so a
	// preview never promises a result the same call would then refuse to write.
	const qint64 cap = documentSizeCap();
	const QByteArray xml = serialiseDocument(&document);
	if (xml.size() > cap)
	{
		return refuseRelinkOverCap(projectPath, xml.size(),
			format == QLatin1String("mmpz") ? QStringLiteral("an expanded document")
				: QStringLiteral("a project file"), out, error);
	}
	out->bytes = xml;
	// An .mmpz is the same XML, qCompress'd (DataFile::writeFile writes exactly
	// this for the mmpz/xptz extensions): writing the plain XML back into a
	// .mmpz would produce a file the loader's qUncompress refuses, so the format
	// the file arrived in is the format it leaves in. The stored bytes are
	// measured against the same cap, exactly as the reader measures them first.
	if (format == QLatin1String("mmpz"))
	{
		QByteArray compressed = qCompress(out->bytes);
		if (compressed.size() > cap)
		{
			return refuseRelinkOverCap(projectPath, compressed.size(),
				QStringLiteral("a stored file"), out, error);
		}
		out->bytes = compressed;
	}
	out->sha256 = controlSha256OfBytes(out->bytes);
	return commitRelink(projectPath, dryRun, out, error);
}

} // namespace control
} // namespace lmms
