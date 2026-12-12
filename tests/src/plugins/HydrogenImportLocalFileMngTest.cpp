/*
 * HydrogenImportLocalFileMngTest.cpp - malformed TinyXML escapes must be safe,
 * and a UTF-8 byte-order mark must not hide the XML declaration from the
 * compatibility check.
 *
 * The converter is run in a child process so the regression catches both an
 * out-of-range read and the old retry loop without hanging the test runner.
 */

#include <QByteArray>
#include <QCoreApplication>
#include <QDomDocument>
#include <QFile>
#include <QProcess>
#include <QStringList>
#include <QTemporaryDir>
#include <QtTest>

#include "LocalFileMng.h"

namespace
{

//! The bytes a writer may put before the declaration; XML allows them once.
QByteArray utf8Bom()
{
	return QByteArray("\xEF\xBB\xBF");
}

//! A Qt XML document: the declaration is the first thing in the file.
QByteArray qtXmlSong()
{
	return QByteArray("<?xml version='1.0' encoding='UTF-8'?>\n"
			  "<song version='0.9.7'><bpm>120</bpm></song>\n");
}

//! A TinyXML-era document: no declaration, so the escape conversion applies.
QByteArray tinyXmlSong()
{
	return QByteArray("<song version='0.9.7'><bpm>120</bpm></song>\n");
}

} // namespace

class HydrogenImportLocalFileMngTest : public QObject
{
	Q_OBJECT

private slots:
	void truncatedEscapeReturnsAndRemainsUnchanged()
	{
		const QList<QByteArray> incompleteEscapes{
			QByteArray("&#x"), QByteArray("&#xA"), QByteArray("&#xAB")};
		for (const QByteArray& escape : incompleteEscapes)
		{
			requireConversionReturns(escape);
		}
	}

	//! Standard-width references are left for the XML parser; they must not loop.
	void standardWidthEscapesReturnAndRemainUnchanged()
	{
		const QList<QByteArray> standardWidthEscapes{
			QByteArray("&#xA;"), QByteArray("&#x444;")};
		for (const QByteArray& escape : standardWidthEscapes)
		{
			requireConversionReturns(escape);
		}
	}

	//! A BOM before the declaration is still a Qt XML document, not TinyXML.
	void bomPrefixedDeclarationIsReadAsQtXml()
	{
		const QString path = writeSong(utf8Bom() + qtXmlSong());
		QVERIFY(!path.isEmpty());
		QVERIFY(!lmms::LocalFileMng::checkTinyXMLCompatMode(path));
		QCOMPARE(parsedRootTag(path), QStringLiteral("song"));
	}

	//! The declaration at byte zero keeps being Qt XML (unchanged behaviour).
	void declarationWithoutBomIsReadAsQtXml()
	{
		const QString path = writeSong(qtXmlSong());
		QVERIFY(!path.isEmpty());
		QVERIFY(!lmms::LocalFileMng::checkTinyXMLCompatMode(path));
		QCOMPARE(parsedRootTag(path), QStringLiteral("song"));
	}

	//! A BOM before a TinyXML document must not end up after the declaration.
	void bomPrefixedTinyXmlDocumentIsConvertedAndParsed()
	{
		const QString path = writeSong(utf8Bom() + tinyXmlSong());
		QVERIFY(!path.isEmpty());
		QVERIFY(lmms::LocalFileMng::checkTinyXMLCompatMode(path));
		QCOMPARE(parsedRootTag(path), QStringLiteral("song"));
	}

	//! A TinyXML document without a BOM keeps using the compatibility path.
	void undeclaredTinyXmlDocumentUsesCompatMode()
	{
		const QString path = writeSong(tinyXmlSong());
		QVERIFY(!path.isEmpty());
		QVERIFY(lmms::LocalFileMng::checkTinyXMLCompatMode(path));
		QCOMPARE(parsedRootTag(path), QStringLiteral("song"));
	}

private:
	//! Writes one document into the test's temporary directory.
	QString writeSong(const QByteArray& contents)
	{
		const QString path =
			m_dir.filePath(QStringLiteral("song-%1.h2song").arg(m_songCount++));
		QFile file(path);
		if (!file.open(QIODevice::WriteOnly))
		{
			return QString();
		}
		const bool written = file.write(contents) == contents.size();
		file.close();
		return written ? path : QString();
	}

	//! The parsed root element's name, or empty when the document did not parse.
	static QString parsedRootTag(const QString& path)
	{
		const QDomDocument document = lmms::LocalFileMng::openXmlDocument(path);
		if (document.elementsByTagName(QStringLiteral("song")).size() != 1)
		{
			return QString();
		}
		return document.documentElement().tagName();
	}

	QTemporaryDir m_dir;
	int m_songCount = 0;

	//! Runs convertFromTinyXMLString in a child, where a hang is killable.
	static void requireConversionReturns(const QByteArray& escape)
	{
		QProcess process;
		process.start(QCoreApplication::applicationFilePath(),
			QStringList{QStringLiteral("--probe-truncated-escape"),
				QString::fromLatin1(escape)});
		QVERIFY2(process.waitForStarted(), qPrintable(process.errorString()));
		if (!process.waitForFinished(2000))
		{
			process.kill();
			process.waitForFinished();
			QFAIL("conversion did not return for an escape");
		}
		QCOMPARE(process.exitStatus(), QProcess::NormalExit);
		QCOMPARE(process.exitCode(), 0);
	}
};

int main(int argc, char** argv)
{
	QCoreApplication app(argc, argv);
	if (app.arguments().size() == 3
		&& app.arguments().at(1) == QStringLiteral("--probe-truncated-escape"))
	{
		const QByteArray escape = app.arguments().at(2).toLatin1();
		QByteArray value("before &#x41; after ");
		value += escape;
		lmms::LocalFileMng::convertFromTinyXMLString(&value);
		return value == QByteArray("before A after ") + escape ? 0 : 1;
	}

	HydrogenImportLocalFileMngTest test;
	return QTest::qExec(&test, argc, argv);
}

#include "HydrogenImportLocalFileMngTest.moc"
