/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_icon_pack_archive.h"
#include "wiredgram/wiredgram_icon_pack_bridge.h"
#include "wiredgram/wiredgram_icon_pack_manager.h"
#include "wiredgram/wiredgram_settings.h"

#include "base/basic_types.h"
#include "tests/test_named_checks.hpp"
#include "wiredgram/wiredgram_files.h"

#include <QtCore/QBuffer>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>
#include <QtGui/QColor>
#include <QtGui/QImage>

#include <rpl/lifetime.h>
#include <zlib.h>

#include <array>
#include <cstring>
#include <optional>
#include <vector>

namespace {

using Test::NamedChecks::Check;
using Test::NamedChecks::FirstFailure;
using namespace WiredGram;
using namespace WiredGram::IconPacks;

[[nodiscard]] QString ExpectTrue(const char *label, bool condition) {
	return condition
		? QString()
		: QString::fromUtf8(label) + u": expected true"_q;
}

void AppendU16Le(QByteArray &out, uint16 value) {
	out.append(char(value & 0xFFU));
	out.append(char((value >> 8) & 0xFFU));
}

void AppendU32Le(QByteArray &out, uint32 value) {
	out.append(char(value & 0xFFU));
	out.append(char((value >> 8) & 0xFFU));
	out.append(char((value >> 16) & 0xFFU));
	out.append(char((value >> 24) & 0xFFU));
}

[[nodiscard]] QByteArray DeflateRaw(const QByteArray &input) {
	auto stream = z_stream{};
	if (deflateInit2(
			&stream,
			Z_DEFAULT_COMPRESSION,
			Z_DEFLATED,
			-MAX_WBITS,
			8,
			Z_DEFAULT_STRATEGY) != Z_OK) {
		return QByteArray();
	}
	const auto cleanup = gsl::finally([&] {
		deflateEnd(&stream);
	});
	stream.next_in = reinterpret_cast<Bytef*>(
		const_cast<char*>(input.constData()));
	stream.avail_in = static_cast<uInt>(input.size());

	auto out = QByteArray();
	auto chunk = std::array<uchar, 16384>{};
	while (true) {
		stream.next_out = chunk.data();
		stream.avail_out = static_cast<uInt>(chunk.size());
		const auto status = deflate(&stream, Z_FINISH);
		const auto produced = chunk.size() - std::size_t(stream.avail_out);
		if (produced > 0) {
			out.append(
				reinterpret_cast<const char*>(chunk.data()),
				qsizetype(produced));
		}
		if (status == Z_STREAM_END) {
			return out;
		}
		if (status != Z_OK) {
			return QByteArray();
		}
	}
}

[[nodiscard]] QByteArray GzipCompress(const QByteArray &input) {
	auto stream = z_stream{};
	if (deflateInit2(
			&stream,
			Z_DEFAULT_COMPRESSION,
			Z_DEFLATED,
			16 + MAX_WBITS,
			8,
			Z_DEFAULT_STRATEGY) != Z_OK) {
		return QByteArray();
	}
	const auto cleanup = gsl::finally([&] {
		deflateEnd(&stream);
	});
	stream.next_in = reinterpret_cast<Bytef*>(
		const_cast<char*>(input.constData()));
	stream.avail_in = static_cast<uInt>(input.size());

	auto out = QByteArray();
	auto chunk = std::array<uchar, 16384>{};
	while (true) {
		stream.next_out = chunk.data();
		stream.avail_out = static_cast<uInt>(chunk.size());
		const auto status = deflate(&stream, Z_FINISH);
		const auto produced = chunk.size() - std::size_t(stream.avail_out);
		if (produced > 0) {
			out.append(
				reinterpret_cast<const char*>(chunk.data()),
				qsizetype(produced));
		}
		if (status == Z_STREAM_END) {
			return out;
		}
		if (status != Z_OK) {
			return QByteArray();
		}
	}
}

struct ZipSpecEntry {
	QByteArray rawName;
	QByteArray data;
	bool deflate = true;
	std::optional<uint32> overrideCrc;
	std::optional<uint32> overrideUncompressedSize;
};

[[nodiscard]] QByteArray BuildZip(const std::vector<ZipSpecEntry> &entries) {
	auto archive = QByteArray();
	auto centralDir = QByteArray();

	for (const auto &entry : entries) {
		const auto localOffset = uint32(archive.size());
		const auto method = entry.deflate ? uint16(8) : uint16(0);
		const auto payload = entry.deflate ? DeflateRaw(entry.data) : entry.data;
		const auto crc = entry.overrideCrc.value_or(uint32(crc32(
			0L,
			reinterpret_cast<const Bytef*>(entry.data.constData()),
			static_cast<uInt>(entry.data.size()))));
		const auto compSize = uint32(payload.size());
		const auto uncompSize = entry.overrideUncompressedSize.value_or(
			uint32(entry.data.size()));
		const auto nameLen = uint16(entry.rawName.size());

		AppendU32Le(archive, 0x04034b50U);
		AppendU16Le(archive, 20);
		AppendU16Le(archive, 0);
		AppendU16Le(archive, method);
		AppendU16Le(archive, 0);
		AppendU16Le(archive, 0);
		AppendU32Le(archive, crc);
		AppendU32Le(archive, compSize);
		AppendU32Le(archive, uncompSize);
		AppendU16Le(archive, nameLen);
		AppendU16Le(archive, 0);
		archive.append(entry.rawName);
		archive.append(payload);

		AppendU32Le(centralDir, 0x02014b50U);
		AppendU16Le(centralDir, 20);
		AppendU16Le(centralDir, 20);
		AppendU16Le(centralDir, 0);
		AppendU16Le(centralDir, method);
		AppendU16Le(centralDir, 0);
		AppendU16Le(centralDir, 0);
		AppendU32Le(centralDir, crc);
		AppendU32Le(centralDir, compSize);
		AppendU32Le(centralDir, uncompSize);
		AppendU16Le(centralDir, nameLen);
		AppendU16Le(centralDir, 0);
		AppendU16Le(centralDir, 0);
		AppendU16Le(centralDir, 0);
		AppendU16Le(centralDir, 0);
		AppendU32Le(centralDir, 0);
		AppendU32Le(centralDir, localOffset);
		centralDir.append(entry.rawName);
	}

	const auto cdOffset = uint32(archive.size());
	const auto cdSize = uint32(centralDir.size());
	const auto count = uint16(entries.size());
	archive.append(centralDir);

	AppendU32Le(archive, 0x06054b50U);
	AppendU16Le(archive, 0);
	AppendU16Le(archive, 0);
	AppendU16Le(archive, count);
	AppendU16Le(archive, count);
	AppendU32Le(archive, cdSize);
	AppendU32Le(archive, cdOffset);
	AppendU16Le(archive, 0);
	return archive;
}

[[nodiscard]] QByteArray MakeSvg(const char *tag) {
	return QByteArray(
		"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"24\" viewBox=\"0 0 24 24\">"
		"<rect id=\"")
		+ QByteArray(tag)
		+ QByteArray("\" x=\"2\" y=\"2\" width=\"20\" height=\"20\" fill=\"#000000\"/></svg>");
}

[[nodiscard]] QByteArray MakePng(
		int width,
		int height,
		bool withAlpha,
		QColor color = QColor(40, 120, 220, 255)) {
	auto image = QImage(
		width,
		height,
		withAlpha ? QImage::Format_ARGB32 : QImage::Format_RGB888);
	image.fill(withAlpha ? Qt::transparent : color);
	if (withAlpha) {
		image.setPixelColor(0, 0, color);
	}
	auto bytes = QByteArray();
	auto buffer = QBuffer(&bytes);
	buffer.open(QIODevice::WriteOnly);
	image.save(&buffer, "PNG");
	return bytes;
}

[[nodiscard]] QByteArray MakeMinimalLosslessWebp(
		int width,
		int height,
		bool alphaUsed) {
	auto chunk = QByteArray();
	chunk.append(char(0x2F));
	const auto bits = uint32(width - 1)
		| (uint32(height - 1) << 14)
		| (uint32(alphaUsed ? 1 : 0) << 28);
	AppendU32Le(chunk, bits);
	chunk.append(QByteArray(4, '\x00'));

	auto webp = QByteArray("RIFF");
	AppendU32Le(webp, uint32(4 + 8 + chunk.size()));
	webp.append("WEBP");
	webp.append("VP8L");
	AppendU32Le(webp, uint32(chunk.size()));
	webp.append(chunk);
	return webp;
}

[[nodiscard]] QByteArray MakeLottieJson(const char *name) {
	return QByteArray("{\"v\":\"5.7.4\",\"fr\":60,\"ip\":0,\"op\":30,\"w\":24,\"h\":24,\"nm\":\"")
		+ QByteArray(name)
		+ QByteArray("\",\"layers\":[]}");
}

[[nodiscard]] QByteArray MakeMetadataBytes(const QJsonObject &obj) {
	return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}

[[nodiscard]] QString CheckZipLayoutsMacOsxAndLongPaths() {
	const auto svgA = MakeSvg("root-a");
	const auto svgB = MakeSvg("long-b");
	const auto longRelPath = QByteArray(
		"nested/segment_alpha_0123456789/segment_beta_0123456789/"
		"segment_gamma_0123456789/segment_delta_0123456789/"
		"very_long_icon_stem_exceeding_128_bytes_cleanly.svg");

	const auto rootMeta = MakeMetadataBytes(QJsonObject{
		{ u"schemaVersion"_q, 1 },
		{ u"packId"_q, u"layout.test-1"_q },
		{ u"packName"_q, u"Layout Test"_q },
		{ u"author"_q, u"@tester"_q },
		{ u"version"_q, u"1.0"_q },
		{ u"icons"_q, QJsonObject{
			{ u"msg_settings"_q, u"settings_stem"_q },
			{ u"ic_send"_q, QString::fromUtf8(longRelPath) },
		} },
	});

	const auto rootZip = BuildZip({
		{ "__MACOSX/", QByteArray(), false },
		{ "__MACOSX/._metadata.json", QByteArray("appledouble"), true },
		{ "metadata.json", rootMeta, false },
		{ "icons/settings_stem.svg", svgA, true },
		{ longRelPath, svgB, true },
	});
	const auto rootRes = ReadIconPackArchive(rootZip);

	const auto wrappedMeta = MakeMetadataBytes(QJsonObject{
		{ u"packId"_q, u"wrapped_pack"_q },
		{ u"packName"_q, u"Wrapped Pack"_q },
		{ u"icons"_q, QJsonObject{
			{ u"msg_settings"_q, u"my_settings.svg"_q },
		} },
	});
	const auto wrappedZip = BuildZip({
		{ "__MACOSX/WrapperFolder/._metadata.json", QByteArray("junk"), true },
		{ "WrapperFolder/", QByteArray(), false },
		{ "WrapperFolder/metadata.json", wrappedMeta, true },
		{ "WrapperFolder/icons/my_settings.svg", svgA, true },
	});
	const auto wrappedRes = ReadIconPackArchive(wrappedZip);

	const auto tooDeepZip = BuildZip({
		{ "a/b/metadata.json", wrappedMeta, true },
		{ "a/b/my_settings.svg", svgA, true },
	});
	const auto tooDeepRes = ReadIconPackArchive(tooDeepZip);

	const auto ambiguousZip = BuildZip({
		{ "a/metadata.json", wrappedMeta, true },
		{ "b/metadata.json", wrappedMeta, true },
		{ "a/my_settings.svg", svgA, true },
	});
	const auto ambiguousRes = ReadIconPackArchive(ambiguousZip);

	return FirstFailure({
		ExpectTrue("long path exceeds 128 bytes", longRelPath.size() > 128),
		ExpectTrue("root zip loads", rootRes.ok()),
		ExpectTrue(
			"root zip metadata parsed",
			rootRes.ok()
				&& rootRes.archive->metadata().packId == u"layout.test-1"_q
				&& rootRes.archive->metadata().packName == u"Layout Test"_q
				&& rootRes.archive->metadata().author == u"@tester"_q
				&& rootRes.archive->metadata().version == u"1.0"_q),
		ExpectTrue(
			"root zip resolves extensionless icon via icons/",
			rootRes.ok()
				&& rootRes.archive->resolveStaticIcon(u"menu/settings"_q) == svgA),
		ExpectTrue(
			"root zip resolves >128 byte path",
			rootRes.ok()
				&& rootRes.archive->resolveStaticIcon(u"chat/input_send"_q) == svgB),
		ExpectTrue("wrapped zip loads", wrappedRes.ok()),
		ExpectTrue(
			"wrapped zip resolves prefixed icon",
			wrappedRes.ok()
				&& wrappedRes.archive->resolveStaticIcon(u"menu/settings"_q) == svgA),
		ExpectTrue(
			"depth-2 metadata rejected",
			!tooDeepRes.ok()
				&& tooDeepRes.errorCode == IconPackErrorCode::MissingMetadata),
		ExpectTrue(
			"ambiguous dual top-level metadata rejected",
			!ambiguousRes.ok()
				&& ambiguousRes.errorCode == IconPackErrorCode::InvalidMetadata),
		ExpectTrue(
			"case-insensitive .icons filename check",
			IsIconPackFileName(u"Solar.ICONS"_q)
				&& IsIconPackFileName(u"pack.icons"_q)
				&& !IsIconPackFileName(u"pack.zip"_q)),
	});
}

[[nodiscard]] QString CheckSecurityLimitsAndZipBombs() {
	const auto validSvg = MakeSvg("ok");
	const auto validMeta = MakeMetadataBytes(QJsonObject{
		{ u"packId"_q, u"limits"_q },
		{ u"packName"_q, u"Limits"_q },
		{ u"icons"_q, QJsonObject{ { u"msg_settings"_q, u"a.svg"_q } } },
	});

	// 1. Archive > 32 MiB rejected immediately.
	const auto hugeArchive = QByteArray(int(kMaxArchiveBytes) + 1, '\x00');
	const auto hugeArchiveRes = ReadIconPackArchive(hugeArchive);

	// 2. Zip bomb: small compressed size, > 64 MiB uncompressed.
	const auto zeroChunk = QByteArray(17 * 1024 * 1024, '\x00');
	const auto zipBomb = BuildZip({
		{ "metadata.json", validMeta, true },
		{ "a.svg", validSvg, true },
		{ "bomb1.bin", zeroChunk, true },
		{ "bomb2.bin", zeroChunk, true },
		{ "bomb3.bin", zeroChunk, true },
		{ "bomb4.bin", zeroChunk, true },
	});
	const auto zipBombRes = ReadIconPackArchive(zipBomb);

	// 3. Lying header zip bomb on metadata.json (header says 100 bytes, actual deflate > 1 MiB).
	const auto bigMetadata = QByteArray(int(kMaxMetadataBytes) + 64, ' ');
	const auto lyingMetaZip = BuildZip({
		{ "metadata.json", bigMetadata, true, std::nullopt, uint32(100) },
	});
	const auto lyingMetaRes = ReadIconPackArchive(lyingMetaZip);

	// 4. Honest > 1 MiB metadata.json rejected.
	const auto bigMetaZip = BuildZip({
		{ "metadata.json", bigMetadata, true },
	});
	const auto bigMetaRes = ReadIconPackArchive(bigMetaZip);

	// 5. > 3,000 entries rejected.
	auto manyEntries = std::vector<ZipSpecEntry>();
	manyEntries.reserve(kMaxZipEntries + 1);
	manyEntries.push_back({ "metadata.json", validMeta, false });
	for (auto i = 0; i != kMaxZipEntries; ++i) {
		manyEntries.push_back({
			QByteArray("e/") + QByteArray::number(i) + ".txt",
			QByteArray("x"),
			false,
		});
	}
	const auto tooManyZip = BuildZip(manyEntries);
	const auto tooManyRes = ReadIconPackArchive(tooManyZip);

	// 6. Single static icon > 1 MiB (only asset) rejected.
	const auto bigSvg = QByteArray(
		"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"24\">")
		+ QByteArray(int(kMaxStaticIconBytes) + 128, ' ')
		+ QByteArray("<rect width=\"10\" height=\"10\"/></svg>");
	const auto bigStaticZip = BuildZip({
		{ "metadata.json", validMeta, true },
		{ "a.svg", bigSvg, true },
	});
	const auto bigStaticRes = ReadIconPackArchive(bigStaticZip);

	// 7. Single Lottie JSON > 4 MiB (only asset) rejected.
	const auto lottieMeta = MakeMetadataBytes(QJsonObject{
		{ u"packId"_q, u"big-lottie"_q },
		{ u"packName"_q, u"Big Lottie"_q },
		{ u"icons"_q, QJsonObject{
			{ u"lottie:voice_and_video"_q, u"anim.json"_q },
		} },
	});
	const auto bigLottie = QByteArray("{\"layers\":[],\"pad\":\"")
		+ QByteArray(int(kMaxLottieBytes) + 128, 'a')
		+ QByteArray("\"}");
	const auto bigLottieZip = BuildZip({
		{ "metadata.json", lottieMeta, true },
		{ "anim.json", bigLottie, true },
	});
	const auto bigLottieRes = ReadIconPackArchive(bigLottieZip);

	// 8. Gzipped .tgs bomb expanding > 4 MiB rejected.
	const auto tgsMeta = MakeMetadataBytes(QJsonObject{
		{ u"packId"_q, u"tgs-bomb"_q },
		{ u"packName"_q, u"TGS Bomb"_q },
		{ u"icons"_q, QJsonObject{
			{ u"lottie:voice_and_video"_q, u"anim.tgs"_q },
		} },
	});
	const auto tgsBombZip = BuildZip({
		{ "metadata.json", tgsMeta, true },
		{ "anim.tgs", GzipCompress(bigLottie), true },
	});
	const auto tgsBombRes = ReadIconPackArchive(tgsBombZip);

	// 9. Bad CRC32 on metadata.json rejected.
	const auto badCrcZip = BuildZip({
		{ "metadata.json", validMeta, true, uint32(0xDEADBEEFU) },
		{ "a.svg", validSvg, true },
	});
	const auto badCrcRes = ReadIconPackArchive(badCrcZip);

	return FirstFailure({
		ExpectTrue(
			"archive > 32 MiB rejected",
			!hugeArchiveRes.ok()
				&& hugeArchiveRes.errorCode == IconPackErrorCode::ArchiveTooLarge),
		ExpectTrue("zip bomb compressed size is compact", zipBomb.size() < 256 * 1024),
		ExpectTrue(
			"uncompressed > 64 MiB zip bomb rejected",
			!zipBombRes.ok()
				&& zipBombRes.errorCode == IconPackErrorCode::UncompressedTooLarge),
		ExpectTrue(
			"lying metadata header bomb rejected",
			!lyingMetaRes.ok()
				&& lyingMetaRes.errorCode == IconPackErrorCode::MetadataTooLarge),
		ExpectTrue(
			"metadata > 1 MiB rejected",
			!bigMetaRes.ok()
				&& bigMetaRes.errorCode == IconPackErrorCode::MetadataTooLarge),
		ExpectTrue(
			"> 3,000 entries rejected",
			!tooManyRes.ok()
				&& tooManyRes.errorCode == IconPackErrorCode::TooManyEntries),
		ExpectTrue(
			"static icon > 1 MiB rejected",
			!bigStaticRes.ok()
				&& bigStaticRes.errorCode == IconPackErrorCode::AssetTooLarge),
		ExpectTrue(
			"lottie > 4 MiB rejected",
			!bigLottieRes.ok()
				&& bigLottieRes.errorCode == IconPackErrorCode::AssetTooLarge),
		ExpectTrue(
			"gzipped .tgs bomb > 4 MiB rejected",
			!tgsBombRes.ok()
				&& tgsBombRes.errorCode == IconPackErrorCode::NoValidAssets),
		ExpectTrue(
			"corrupt CRC rejected",
			!badCrcRes.ok()
				&& badCrcRes.errorCode == IconPackErrorCode::InvalidArchive),
		ExpectTrue(
			"garbage bytes rejected",
			ReadIconPackArchive(QByteArray("not-a-zip")).errorCode
				== IconPackErrorCode::InvalidArchive),
	});
}

[[nodiscard]] QString CheckUnsafePathsMetadataAndReservedSolar() {
	const auto svg = MakeSvg("safe");
	const auto okMeta = MakeMetadataBytes(QJsonObject{
		{ u"packId"_q, u"pathcheck"_q },
		{ u"packName"_q, u"Path Check"_q },
		{ u"icons"_q, QJsonObject{ { u"msg_settings"_q, u"a.svg"_q } } },
	});

	const auto traversalZip = BuildZip({
		{ "metadata.json", okMeta, true },
		{ "../escape.svg", svg, true },
	});
	const auto midTraversalZip = BuildZip({
		{ "metadata.json", okMeta, true },
		{ "icons/../../escape.svg", svg, true },
	});
	const auto absoluteZip = BuildZip({
		{ "metadata.json", okMeta, true },
		{ "/etc/passwd", svg, true },
	});
	const auto driveZip = BuildZip({
		{ "metadata.json", okMeta, true },
		{ "C:/windows/evil.svg", svg, true },
	});
	const auto backslashZip = BuildZip({
		{ "metadata.json", okMeta, true },
		{ "icons\\a.svg", svg, true },
	});
	auto nulName = QByteArray("icons/a");
	nulName.append('\0');
	nulName.append("b.svg");
	const auto nulZip = BuildZip({
		{ "metadata.json", okMeta, true },
		{ nulName, svg, true },
	});

	const auto metaTraversalZip = BuildZip({
		{ "metadata.json", MakeMetadataBytes(QJsonObject{
			{ u"packId"_q, u"m1"_q },
			{ u"packName"_q, u"M1"_q },
			{ u"icons"_q, QJsonObject{ { u"msg_settings"_q, u"../secret.svg"_q } } },
		}), true },
		{ "a.svg", svg, true },
	});
	const auto metaBackslashZip = BuildZip({
		{ "metadata.json", MakeMetadataBytes(QJsonObject{
			{ u"packId"_q, u"m2"_q },
			{ u"packName"_q, u"M2"_q },
			{ u"icons"_q, QJsonObject{ { u"msg_settings"_q, u"icons\\a.svg"_q } } },
		}), true },
		{ "a.svg", svg, true },
	});

	const auto badJsonZip = BuildZip({
		{ "metadata.json", QByteArray("{not-json"), true },
	});
	const auto missingIdZip = BuildZip({
		{ "metadata.json", MakeMetadataBytes(QJsonObject{
			{ u"packName"_q, u"No ID"_q },
			{ u"icons"_q, QJsonObject{ { u"msg_settings"_q, u"a.svg"_q } } },
		}), true },
		{ "a.svg", svg, true },
	});
	const auto dotIdZip = BuildZip({
		{ "metadata.json", MakeMetadataBytes(QJsonObject{
			{ u"packId"_q, u".hidden"_q },
			{ u"packName"_q, u"Hidden"_q },
			{ u"icons"_q, QJsonObject{ { u"msg_settings"_q, u"a.svg"_q } } },
		}), true },
		{ "a.svg", svg, true },
	});
	const auto emptyTablesZip = BuildZip({
		{ "metadata.json", MakeMetadataBytes(QJsonObject{
			{ u"packId"_q, u"empty"_q },
			{ u"packName"_q, u"Empty"_q },
			{ u"icons"_q, QJsonObject{} },
		}), true },
	});
	const auto nonStringMapZip = BuildZip({
		{ "metadata.json", MakeMetadataBytes(QJsonObject{
			{ u"packId"_q, u"badmap"_q },
			{ u"packName"_q, u"Bad Map"_q },
			{ u"icons"_q, QJsonObject{ { u"msg_settings"_q, 123 } } },
		}), true },
	});

	const auto solarZip = BuildZip({
		{ "metadata.json", MakeMetadataBytes(QJsonObject{
			{ u"packId"_q, u"solar"_q },
			{ u"packName"_q, u"Solar"_q },
			{ u"author"_q, u"@r4in80w"_q },
			{ u"version"_q, u"1"_q },
			{ u"icons"_q, QJsonObject{ { u"msg_settings"_q, u"a.svg"_q } } },
		}), true },
		{ "a.svg", svg, true },
	});
	const auto upperSolarZip = BuildZip({
		{ "metadata.json", MakeMetadataBytes(QJsonObject{
			{ u"packId"_q, u"SOLAR"_q },
			{ u"packName"_q, u"Solar Upper"_q },
			{ u"icons"_q, QJsonObject{ { u"msg_settings"_q, u"a.svg"_q } } },
		}), true },
		{ "a.svg", svg, true },
	});

	const auto externalSolar = ReadIconPackArchive(solarZip);
	const auto externalUpperSolar = ReadIconPackArchive(upperSolarZip);
	const auto bundledSolar = ReadIconPackArchive(
		solarZip,
		IconPackReadOptions{ .allowReservedPackId = true });

	return FirstFailure({
		ExpectTrue(
			"leading .. rejected",
			ReadIconPackArchive(traversalZip).errorCode
				== IconPackErrorCode::UnsafePath),
		ExpectTrue(
			"mid .. rejected",
			ReadIconPackArchive(midTraversalZip).errorCode
				== IconPackErrorCode::UnsafePath),
		ExpectTrue(
			"absolute / rejected",
			ReadIconPackArchive(absoluteZip).errorCode
				== IconPackErrorCode::UnsafePath),
		ExpectTrue(
			"drive prefix rejected",
			ReadIconPackArchive(driveZip).errorCode
				== IconPackErrorCode::UnsafePath),
		ExpectTrue(
			"backslash rejected",
			ReadIconPackArchive(backslashZip).errorCode
				== IconPackErrorCode::UnsafePath),
		ExpectTrue(
			"NUL byte rejected",
			ReadIconPackArchive(nulZip).errorCode
				== IconPackErrorCode::UnsafePath),
		ExpectTrue(
			"metadata .. target rejected",
			ReadIconPackArchive(metaTraversalZip).errorCode
				== IconPackErrorCode::UnsafePath),
		ExpectTrue(
			"metadata backslash target rejected",
			ReadIconPackArchive(metaBackslashZip).errorCode
				== IconPackErrorCode::UnsafePath),
		ExpectTrue(
			"malformed JSON rejected",
			ReadIconPackArchive(badJsonZip).errorCode
				== IconPackErrorCode::InvalidMetadata),
		ExpectTrue(
			"missing packId rejected",
			ReadIconPackArchive(missingIdZip).errorCode
				== IconPackErrorCode::InvalidMetadata),
		ExpectTrue(
			"dot-prefixed packId rejected",
			ReadIconPackArchive(dotIdZip).errorCode
				== IconPackErrorCode::InvalidMetadata),
		ExpectTrue(
			"empty icons/desktop rejected",
			ReadIconPackArchive(emptyTablesZip).errorCode
				== IconPackErrorCode::InvalidMetadata),
		ExpectTrue(
			"non-string icon target rejected",
			ReadIconPackArchive(nonStringMapZip).errorCode
				== IconPackErrorCode::InvalidMetadata),
		ExpectTrue(
			"external solar packId rejected",
			!externalSolar.ok()
				&& externalSolar.errorCode == IconPackErrorCode::ReservedPackId),
		ExpectTrue(
			"external SOLAR packId rejected case-insensitively",
			!externalUpperSolar.ok()
				&& externalUpperSolar.errorCode == IconPackErrorCode::ReservedPackId),
		ExpectTrue(
			"bundled solar packId accepted when explicitly allowed",
			bundledSolar.ok()
				&& bundledSolar.archive->metadata().packId == u"solar"_q),
	});
}

[[nodiscard]] QString CheckDesktopOverAndroidPrecedenceAndLottie() {
	const auto svgDesktop = MakeSvg("desktop-win");
	const auto svgSlash = MakeSvg("slash-win");
	const auto svgAndroidPrimary = MakeSvg("android-primary");
	const auto svgAndroidSecondary = MakeSvg("android-secondary");
	const auto alphaPng = MakePng(16, 16, true);
	const auto alphaWebp = MakeMinimalLosslessWebp(24, 24, true);
	const auto lottieJson = MakeLottieJson("voice_anim");
	const auto tgsBytes = GzipCompress(MakeLottieJson("mute_anim"));
	const auto frame0Svg = MakeSvg("frame-0");
	const auto frame30Svg = MakeSvg("frame-30");

	const auto packZip = BuildZip({
		{ "metadata.json", MakeMetadataBytes(QJsonObject{
			{ u"packId"_q, u"precedence"_q },
			{ u"packName"_q, u"Precedence Pack"_q },
			{ u"desktop"_q, QJsonObject{
				{ u"menu/settings"_q, u"desktop_settings.svg"_q },
				{ u"title_back"_q, u"back_webp.webp"_q },
			} },
			{ u"icons"_q, QJsonObject{
				{ u"menu/settings"_q, u"slash_settings.svg"_q },
				{ u"msg_settings"_q, u"android_settings.svg"_q },
				{ u"menu/delete"_q, u"slash_delete.svg"_q },
				{ u"msg_delete"_q, u"android_delete.svg"_q },
				{ u"call"_q, u"android_call_primary.svg"_q },
				{ u"profile_phone"_q, u"android_call_secondary.svg"_q },
				{ u"ic_send"_q, u"send_alpha.png"_q },
				{ u"lottie:voice_and_video"_q, u"voice.json"_q },
				{ u"lottie:profile_muting"_q, u"mute.tgs"_q },
				{ u"lottie:photo_editor_pen@30"_q, u"f30.svg"_q },
				{ u"lottie:photo_editor_pen@0"_q, u"f0.svg"_q },
				{ u"lottie:toast_pin"_q, u"f0.svg"_q },
			} },
		}), true },
		{ "desktop_settings.svg", svgDesktop, true },
		{ "back_webp.webp", alphaWebp, true },
		{ "slash_settings.svg", svgSlash, true },
		{ "android_settings.svg", svgAndroidPrimary, true },
		{ "slash_delete.svg", svgSlash, true },
		{ "android_delete.svg", svgAndroidSecondary, true },
		{ "android_call_primary.svg", svgAndroidPrimary, true },
		{ "android_call_secondary.svg", svgAndroidSecondary, true },
		{ "send_alpha.png", alphaPng, true },
		{ "voice.json", lottieJson, true },
		{ "mute.tgs", tgsBytes, true },
		{ "f0.svg", frame0Svg, true },
		{ "f30.svg", frame30Svg, true },
	});

	const auto res = ReadIconPackArchive(packZip);
	if (!res.ok()) {
		return u"precedence pack failed to load: "_q + res.error;
	}
	const auto &archive = *res.archive;
	const auto bridgedVoice = archive.resolveLottie(
		u":/animations/chat/voice_to_video.tgs"_q);
	const auto bridgedMute = archive.resolveLottie(u"profile_muting"_q);
	const auto penKeyframes = archive.resolveLottie(u"photo_editor_pen"_q);
	const auto bareStaticLottie = archive.resolveLottie(u"toast/pin"_q);

	return FirstFailure({
		ExpectTrue(
			"bridge table has >= 500 verified desktop stems",
			AllBridgedDesktopKeys().size() >= 500),
		ExpectTrue(
			"desktop map wins over slash-qualified icons and android bridge",
			archive.resolveStaticIcon(u"menu/settings"_q) == svgDesktop),
		ExpectTrue(
			"normalized gui/icons/*.svg lookup hits desktop entry",
			archive.resolveStaticIcon(u"gui/icons/menu/settings.svg"_q) == svgDesktop),
		ExpectTrue(
			"slash-qualified icons entry beats android bridge",
			archive.resolveStaticIcon(u"menu/delete"_q) == svgSlash),
		ExpectTrue(
			"android bridge resolves calls/call_answer using priority order",
			archive.resolveStaticIcon(u"calls/call_answer"_q) == svgAndroidPrimary),
		ExpectTrue(
			"alpha PNG accepted and bridged for chat/input_send",
			archive.resolveStaticIcon(u"chat/input_send"_q) == alphaPng),
		ExpectTrue(
			"alpha WebP accepted for desktop title_back",
			archive.resolveStaticIcon(u"title_back"_q) == alphaWebp),
		ExpectTrue(
			"lottie JSON bridged from voice_and_video to chat/voice_to_video",
			bridgedVoice.has_value()
				&& bridgedVoice->kind == LottieOverrideKind::Animation
				&& bridgedVoice->animationBytes == lottieJson),
		ExpectTrue(
			"lottie gzipped .tgs accepted for profile_muting",
			bridgedMute.has_value()
				&& bridgedMute->kind == LottieOverrideKind::Animation
				&& bridgedMute->animationBytes == tgsBytes),
		ExpectTrue(
			"lottie @frame keyframes sorted ascending",
			penKeyframes.has_value()
				&& penKeyframes->kind == LottieOverrideKind::StaticKeyframes
				&& penKeyframes->keyframes.size() == 2
				&& penKeyframes->keyframes[0].frame == 0
				&& penKeyframes->keyframes[0].assetBytes == frame0Svg
				&& penKeyframes->keyframes[1].frame == 30
				&& penKeyframes->keyframes[1].assetBytes == frame30Svg),
		ExpectTrue(
			"bare image-typed lottie key defaults to frame 0 and bridges toast/pin",
			bareStaticLottie.has_value()
				&& bareStaticLottie->kind == LottieOverrideKind::StaticKeyframes
				&& bareStaticLottie->keyframes.size() == 1
				&& bareStaticLottie->keyframes[0].frame == 0
				&& bareStaticLottie->keyframes[0].assetBytes == frame0Svg),
		ExpectTrue("resolved desktop count > 0", archive.resolvedDesktopIconCount() >= 5),
		ExpectTrue("lottie override count is 4", archive.lottieOverrideCount() == 4),
		ExpectTrue("zero skipped assets", archive.skippedAssetCount() == 0),
	});
}

[[nodiscard]] QString CheckTopWinsStackingAndSilentAssetFallthrough() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	auto settings = Settings(Settings::DefaultPath(tempDir.path()));
	auto manager = IconPackManager(
		settings,
		IconPackManager::DefaultStorageDir(tempDir.path()));

	const auto bottomSettings = MakeSvg("bottom-settings");
	const auto bottomSend = MakeSvg("bottom-send");
	const auto bottomDelete = MakeSvg("bottom-delete");
	const auto bottomPin = MakeSvg("bottom-pin");
	const auto bottomCall = MakeSvg("bottom-call");
	const auto bottomEdit = MakeSvg("bottom-edit");
	const auto bottomBack = MakeSvg("bottom-back");
	const auto bottomLottie = MakeLottieJson("bottom-lottie");

	const auto bottomZip = BuildZip({
		{ "metadata.json", MakeMetadataBytes(QJsonObject{
			{ u"packId"_q, u"bottom"_q },
			{ u"packName"_q, u"Bottom Pack"_q },
			{ u"icons"_q, QJsonObject{
				{ u"msg_settings"_q, u"settings.svg"_q },
				{ u"ic_send"_q, u"send.svg"_q },
				{ u"msg_delete"_q, u"delete.svg"_q },
				{ u"msg_pin"_q, u"pin.svg"_q },
				{ u"call"_q, u"call.svg"_q },
				{ u"msg_edit"_q, u"edit.svg"_q },
				{ u"ic_ab_back"_q, u"back.svg"_q },
				{ u"lottie:voice_and_video"_q, u"voice.json"_q },
			} },
		}), true },
		{ "settings.svg", bottomSettings, true },
		{ "send.svg", bottomSend, true },
		{ "delete.svg", bottomDelete, true },
		{ "pin.svg", bottomPin, true },
		{ "call.svg", bottomCall, true },
		{ "edit.svg", bottomEdit, true },
		{ "back.svg", bottomBack, true },
		{ "voice.json", bottomLottie, true },
	});

	const auto topSettings = MakeSvg("top-settings");
	const auto opaquePng = MakePng(16, 16, false);
	const auto widePng = MakePng(4097, 4, true);
	const auto opaqueWebp = MakeMinimalLosslessWebp(16, 16, false);
	const auto scriptSvg = QByteArray(
		"<svg xmlns=\"http://www.w3.org/2000/svg\"><script>alert(1)</script><rect/></svg>");
	const auto externalHrefSvg = QByteArray(
		"<svg xmlns=\"http://www.w3.org/2000/svg\"><use href=\"https://evil.example/a.svg#x\"/></svg>");
	const auto oversizedSvg = QByteArray(
		"<svg xmlns=\"http://www.w3.org/2000/svg\">")
		+ QByteArray(int(kMaxStaticIconBytes) + 64, ' ')
		+ QByteArray("<rect/></svg>");

	const auto topZip = BuildZip({
		{ "metadata.json", MakeMetadataBytes(QJsonObject{
			{ u"packId"_q, u"top"_q },
			{ u"packName"_q, u"Top Pack"_q },
			{ u"icons"_q, QJsonObject{
				{ u"msg_settings"_q, u"valid.svg"_q },
				{ u"ic_send"_q, u"corrupt.png"_q },
				{ u"msg_delete"_q, u"opaque.png"_q },
				{ u"msg_pin"_q, u"script.svg"_q },
				{ u"call"_q, u"external.svg"_q },
				{ u"msg_edit"_q, u"oversized.svg"_q },
				{ u"ic_ab_back"_q, u"wide.png"_q },
				{ u"msg_archive"_q, u"opaque.webp"_q },
				{ u"lottie:voice_and_video"_q, u"bad.json"_q },
			} },
		}), true },
		{ "valid.svg", topSettings, true },
		{ "corrupt.png", QByteArray("\x89PNG\r\n\x1A\nnot-valid-png", 21), true },
		{ "opaque.png", opaquePng, true },
		{ "script.svg", scriptSvg, true },
		{ "external.svg", externalHrefSvg, true },
		{ "oversized.svg", oversizedSvg, true },
		{ "wide.png", widePng, true },
		{ "opaque.webp", opaqueWebp, true },
		{ "bad.json", QByteArray("{\"not_lottie\":true}"), true },
	});

	const auto installBottom = manager.installFromBytes(bottomZip, true);
	const auto installTop = manager.installFromBytes(topZip, true);
	if (!installBottom.ok() || !installTop.ok()) {
		return u"failed to install top/bottom packs"_q;
	}

	const auto topSummary = manager.packSummary(u"top"_q);
	const auto resolver = manager.makeStaticIconResolver();

	// Top is at index 0, Bottom at index 1 -> Top wins valid icons; bad assets silently fall through to Bottom or Stock!
	const auto settingsTopWins = resolver(QLatin1String("menu/settings")) == topSettings;
	const auto corruptFallsThrough = resolver(QLatin1String("chat/input_send")) == bottomSend;
	const auto opaquePngFallsThrough = resolver(QLatin1String("menu/delete")) == bottomDelete;
	const auto scriptSvgFallsThrough = resolver(QLatin1String("calls/navbar_pin")) == bottomPin;
	const auto extHrefFallsThrough = resolver(QLatin1String("calls/call_answer")) == bottomCall;
	const auto oversizedFallsThrough = resolver(QLatin1String("chat/input_edit")) == bottomEdit;
	const auto widePngFallsThrough = resolver(QLatin1String("title_back")) == bottomBack;
	const auto opaqueWebpFallsToStock = resolver(QLatin1String("folders/archive")).isEmpty();
	const auto badLottieFallsThrough = [&] {
		const auto resolved = manager.resolveLottie(u"chat/voice_to_video"_q);
		return resolved.has_value()
			&& resolved->packId == u"bottom"_q
			&& resolved->overrideData.animationBytes == bottomLottie;
	}();

	// Reorder Bottom above Top -> Bottom now wins menu/settings.
	manager.setOrder({ u"bottom"_q, u"top"_q });
	const auto bottomWinsAfterReorder
		= resolver(QLatin1String("menu/settings")) == bottomSettings;

	// Disable Bottom -> Top wins menu/settings again.
	manager.setPackEnabled(u"bottom"_q, false);
	const auto topWinsAfterDisableBottom
		= resolver(QLatin1String("menu/settings")) == topSettings;

	// Disable Top -> Stock Telegram (empty).
	manager.setPackEnabled(u"top"_q, false);
	const auto stockWhenAllDisabled
		= resolver(QLatin1String("menu/settings")).isEmpty();

	return FirstFailure({
		ExpectTrue("top pack tracks all 8 skipped bad assets",
			topSummary.has_value() && topSummary->skippedAssetCount == 8),
		ExpectTrue("top valid icon wins", settingsTopWins),
		ExpectTrue("corrupt PNG silently falls through to bottom", corruptFallsThrough),
		ExpectTrue("non-alpha PNG silently falls through to bottom", opaquePngFallsThrough),
		ExpectTrue("script SVG silently falls through to bottom", scriptSvgFallsThrough),
		ExpectTrue("external href SVG silently falls through to bottom", extHrefFallsThrough),
		ExpectTrue("oversized static asset silently falls through to bottom", oversizedFallsThrough),
		ExpectTrue(">4096px PNG silently falls through to bottom", widePngFallsThrough),
		ExpectTrue("non-alpha WebP silently falls through to stock", opaqueWebpFallsToStock),
		ExpectTrue("invalid Lottie JSON silently falls through to bottom", badLottieFallsThrough),
		ExpectTrue("reordering swaps top-wins winner", bottomWinsAfterReorder),
		ExpectTrue("disabling top pack falls through", topWinsAfterDisableBottom),
		ExpectTrue("all disabled returns stock empty", stockWhenAllDisabled),
	});
}

[[nodiscard]] QString CheckLifecycleInstallUpdateExportDeleteAndBundled() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	const auto storageDir = IconPackManager::DefaultStorageDir(tempDir.path());
	const auto expectedStorage = QDir(tempDir.path()).filePath(
		u"tdata/wiredgram_icon_packs"_q);
	auto settings = Settings(Settings::DefaultPath(tempDir.path()));
	auto manager = std::make_unique<IconPackManager>(settings, storageDir);

	auto changeSignals = 0;
	auto lifetime = rpl::lifetime();
	manager->changes() | rpl::on_next([&] {
		++changeSignals;
	}, lifetime);

	const auto solarSvg = MakeSvg("solar-v1");
	const auto solarZip = BuildZip({
		{ "metadata.json", MakeMetadataBytes(QJsonObject{
			{ u"packId"_q, u"solar"_q },
			{ u"packName"_q, u"Solar"_q },
			{ u"author"_q, u"@r4in80w"_q },
			{ u"version"_q, u"1"_q },
			{ u"icons"_q, QJsonObject{ { u"msg_settings"_q, u"s.svg"_q } } },
		}), true },
		{ "s.svg", solarSvg, true },
	});
	const auto regBundled = manager->registerBundledPack(solarZip);

	const auto externalSolarAttempt = manager->installFromBytes(solarZip, true);

	auto deleteBundledErr = QString();
	const auto deleteBundledOk = manager->deletePack(u"solar"_q, &deleteBundledErr);

	const auto exportSolarPath = tempDir.filePath(u"exported_solar.icons"_q);
	auto exportSolarErr = QString();
	const auto exportSolarOk = manager->exportPack(
		u"solar"_q,
		exportSolarPath,
		&exportSolarErr);
	const auto reReadExportedSolar = ReadIconPackFile(
		exportSolarPath,
		IconPackReadOptions{ .allowReservedPackId = true });

	const auto packAV1Svg = MakeSvg("packA-v1");
	const auto packAV1Zip = BuildZip({
		{ "metadata.json", MakeMetadataBytes(QJsonObject{
			{ u"packId"_q, u"pack-a"_q },
			{ u"packName"_q, u"Pack A"_q },
			{ u"version"_q, u"1.0"_q },
			{ u"icons"_q, QJsonObject{ { u"msg_settings"_q, u"a.svg"_q } } },
		}), true },
		{ "a.svg", packAV1Svg, true },
	});
	const auto packBSvg = MakeSvg("packB-v1");
	const auto packBZip = BuildZip({
		{ "metadata.json", MakeMetadataBytes(QJsonObject{
			{ u"packId"_q, u"pack-b"_q },
			{ u"packName"_q, u"Pack B"_q },
			{ u"version"_q, u"1.0"_q },
			{ u"icons"_q, QJsonObject{ { u"ic_send"_q, u"b.svg"_q } } },
		}), true },
		{ "b.svg", packBSvg, true },
	});

	const auto inspectBefore = manager->inspectBytes(packAV1Zip);
	const auto installA = manager->installFromBytes(packAV1Zip, false);
	const auto installB = manager->installFromBytes(packBZip, true);
	const auto orderAfterInstalls = manager->order();

	// Now pack-b is at index 0 (enabled), pack-a is at index 1 (disabled), solar at index 2 (disabled).
	const auto packAV2Svg = MakeSvg("packA-v2");
	const auto packAV2Zip = BuildZip({
		{ "metadata.json", MakeMetadataBytes(QJsonObject{
			{ u"packId"_q, u"pack-a"_q },
			{ u"packName"_q, u"Pack A Updated"_q },
			{ u"version"_q, u"2.0"_q },
			{ u"icons"_q, QJsonObject{ { u"msg_settings"_q, u"a.svg"_q } } },
		}), true },
		{ "a.svg", packAV2Svg, true },
	});
	const auto inspectUpdate = manager->inspectBytes(packAV2Zip);
	// Update with enableAfterInstall=true: must PRESERVE disabled state and index 1!
	const auto updateA = manager->installFromBytes(packAV2Zip, true);
	const auto orderAfterUpdate = manager->order();
	const auto enabledAfterUpdate = manager->enabledIds();
	const auto summaryAAfterUpdate = manager->packSummary(u"pack-a"_q);

	// Enable pack-a and verify v2 artwork resolves.
	manager->setPackEnabled(u"pack-a"_q, true);
	const auto v2Resolves
		= manager->resolveStaticIcon(QLatin1String("menu/settings")) == packAV2Svg;

	// Export user pack-a.
	const auto exportAPath = tempDir.filePath(u"exported_a.icons"_q);
	auto exportAErr = QString();
	const auto exportAOk = manager->exportPack(u"pack-a"_q, exportAPath, &exportAErr);
	const auto reReadExportedA = ReadIconPackFile(exportAPath);

	// Delete user pack-a.
	const auto packAOnDisk = QDir(storageDir).filePath(u"pack-a.icons"_q);
	const auto existedBeforeDelete = QFileInfo::exists(packAOnDisk);
	auto deleteAErr = QString();
	const auto deleteAOk = manager->deletePack(u"pack-a"_q, &deleteAErr);
	const auto goneAfterDelete = !QFileInfo::exists(packAOnDisk);

	// Verify resolver callback stays safe after manager destruction.
	const auto staticResolver = manager->makeStaticIconResolver();
	const auto lottieResolver = manager->makeLottieResolver();
	const auto resolvedBeforeDestroy
		= staticResolver(QLatin1String("chat/input_send")) == packBSvg;
	manager.reset();
	const auto safeAfterDestroy
		= staticResolver(QLatin1String("chat/input_send")).isEmpty()
		&& !lottieResolver(u"chat/voice_to_video"_q).has_value();

	return FirstFailure({
		ExpectTrue("default storage dir matches tdata/wiredgram_icon_packs",
			storageDir == expectedStorage),
		ExpectTrue("bundled solar registered", regBundled.ok()),
		ExpectTrue(
			"external install claiming solar rejected",
			!externalSolarAttempt.ok()
				&& externalSolarAttempt.errorCode == IconPackErrorCode::ReservedPackId),
		ExpectTrue(
			"bundled solar cannot be deleted",
			!deleteBundledOk && !deleteBundledErr.isEmpty()),
		ExpectTrue(
			"bundled solar exports cleanly",
			exportSolarOk && exportSolarErr.isEmpty() && reReadExportedSolar.ok()),
		ExpectTrue(
			"inspect before install reports new",
			inspectBefore.ok() && !inspectBefore.isUpdate),
		ExpectTrue("install A succeeded", installA.ok() && !installA.updated),
		ExpectTrue("install B succeeded", installB.ok() && !installB.updated),
		ExpectTrue(
			"new installs prepended to top of stack",
			orderAfterInstalls == QStringList({ u"pack-b"_q, u"pack-a"_q, u"solar"_q })),
		ExpectTrue(
			"inspect before update reports isUpdate and existingVersion",
			inspectUpdate.ok()
				&& inspectUpdate.isUpdate
				&& inspectUpdate.existingVersion == u"1.0"_q),
		ExpectTrue(
			"in-place update reports updated & version transition",
			updateA.ok()
				&& updateA.updated
				&& updateA.previousVersion == u"1.0"_q
				&& updateA.newVersion == u"2.0"_q),
		ExpectTrue(
			"in-place update preserves stack position",
			orderAfterUpdate == QStringList({ u"pack-b"_q, u"pack-a"_q, u"solar"_q })),
		ExpectTrue(
			"in-place update preserves enabled state (still disabled)",
			enabledAfterUpdate == QStringList({ u"pack-b"_q })),
		ExpectTrue(
			"in-place update refreshes metadata",
			summaryAAfterUpdate.has_value()
				&& summaryAAfterUpdate->metadata.version == u"2.0"_q
				&& summaryAAfterUpdate->metadata.packName == u"Pack A Updated"_q),
		ExpectTrue("updated v2 artwork resolves when enabled", v2Resolves),
		ExpectTrue(
			"user pack exports cleanly",
			exportAOk && exportAErr.isEmpty() && reReadExportedA.ok()
				&& reReadExportedA.archive->metadata().version == u"2.0"_q),
		ExpectTrue("pack-a existed on disk before delete", existedBeforeDelete),
		ExpectTrue("delete user pack succeeded", deleteAOk && deleteAErr.isEmpty()),
		ExpectTrue("pack-a removed from disk after delete", goneAfterDelete),
		ExpectTrue("reactive changes fired across mutations", changeSignals >= 6),
		ExpectTrue("resolver worked before manager destroyed", resolvedBeforeDestroy),
		ExpectTrue("resolver safely returns empty after manager destroyed", safeAfterDestroy),
	});
}

[[nodiscard]] QString CheckSettingsPersistenceAndStartupPruning() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	const auto settingsPath = Settings::DefaultPath(tempDir.path());
	const auto storageDir = IconPackManager::DefaultStorageDir(tempDir.path());

	const auto solarZip = BuildZip({
		{ "metadata.json", MakeMetadataBytes(QJsonObject{
			{ u"packId"_q, u"solar"_q },
			{ u"packName"_q, u"Solar"_q },
			{ u"author"_q, u"@r4in80w"_q },
			{ u"icons"_q, QJsonObject{ { u"msg_settings"_q, u"s.svg"_q } } },
		}), true },
		{ "s.svg", MakeSvg("solar"), true },
	});
	const auto alphaZip = BuildZip({
		{ "metadata.json", MakeMetadataBytes(QJsonObject{
			{ u"packId"_q, u"alpha"_q },
			{ u"packName"_q, u"Alpha"_q },
			{ u"icons"_q, QJsonObject{ { u"ic_send"_q, u"a.svg"_q } } },
		}), true },
		{ "a.svg", MakeSvg("alpha"), true },
	});
	const auto betaZip = BuildZip({
		{ "metadata.json", MakeMetadataBytes(QJsonObject{
			{ u"packId"_q, u"beta"_q },
			{ u"packName"_q, u"Beta"_q },
			{ u"icons"_q, QJsonObject{ { u"msg_delete"_q, u"b.svg"_q } } },
		}), true },
		{ "b.svg", MakeSvg("beta"), true },
	});

	{
		auto settings = Settings(settingsPath);
		settings.load();
		auto manager = IconPackManager(settings, storageDir);
		manager.registerBundledPack(solarZip);
		manager.loadFromDisk();
		manager.installFromBytes(alphaZip, true);
		manager.installFromBytes(betaZip, true);
		manager.setPackEnabled(u"solar"_q, true);
		manager.setOrder({ u"alpha"_q, u"solar"_q, u"beta"_q });
		auto flushErr = QString();
		if (!settings.flush(&flushErr)) {
			return u"settings flush failed: "_q + flushErr;
		}
	}

	// Simulate fresh restart with all packs present.
	{
		auto settings = Settings(settingsPath);
		const auto loaded = settings.load();
		if (!loaded.ok()) {
			return u"settings reload failed"_q;
		}
		auto manager = IconPackManager(settings, storageDir);
		manager.registerBundledPack(solarZip);
		manager.loadFromDisk();

		if (manager.order() != QStringList({ u"alpha"_q, u"solar"_q, u"beta"_q })) {
			return u"persisted order not restored on restart"_q;
		}
		if (manager.enabledIds() != QStringList({ u"alpha"_q, u"solar"_q, u"beta"_q })) {
			return u"persisted enabledIds not restored on restart"_q;
		}
		if (manager.resolveStaticIcon(QLatin1String("ic_send")).isEmpty()
			&& manager.resolveStaticIcon(QLatin1String("chat/input_send")).isEmpty()) {
			return u"restored alpha pack did not resolve chat/input_send"_q;
		}
	}

	// Manually delete alpha.icons from disk and restart -> must silently prune alpha!
	const auto alphaPath = QDir(storageDir).filePath(u"alpha.icons"_q);
	if (!QFile::remove(alphaPath)) {
		return u"failed to remove alpha.icons to simulate manual deletion"_q;
	}

	{
		auto settings = Settings(settingsPath);
		settings.load();
		auto manager = IconPackManager(settings, storageDir);
		manager.registerBundledPack(solarZip);
		manager.loadFromDisk();

		const auto prunedOrder = manager.order();
		const auto prunedEnabled = manager.enabledIds();
		const auto persistedOrder = settings.stringListValue(
			Settings::Section::IconPacks,
			QString(kSettingsOrderKey));
		const auto persistedEnabled = settings.stringListValue(
			Settings::Section::IconPacks,
			QString(kSettingsEnabledKey));

		return FirstFailure({
			ExpectTrue(
				"missing alpha pruned from manager order",
				prunedOrder == QStringList({ u"solar"_q, u"beta"_q })),
			ExpectTrue(
				"missing alpha pruned from manager enabled",
				prunedEnabled == QStringList({ u"solar"_q, u"beta"_q })),
			ExpectTrue(
				"missing alpha pruned from persisted Settings order",
				persistedOrder == QStringList({ u"solar"_q, u"beta"_q })),
			ExpectTrue(
				"missing alpha pruned from persisted Settings enabled",
				persistedEnabled == QStringList({ u"solar"_q, u"beta"_q })),
			ExpectTrue(
				"pruned alpha icon falls back to stock",
				manager.resolveStaticIcon(QLatin1String("chat/input_send")).isEmpty()),
			ExpectTrue(
				"surviving beta and solar still resolve",
				!manager.resolveStaticIcon(QLatin1String("menu/delete")).isEmpty()
					&& !manager.resolveStaticIcon(QLatin1String("menu/settings")).isEmpty()),
		});
	}
}

[[nodiscard]] std::vector<Check> Checks() {
	return {
		{
			"icon-packs.zip-layouts-macosx-and-long-paths",
			CheckZipLayoutsMacOsxAndLongPaths,
		},
		{
			"icon-packs.security-limits-and-zip-bombs",
			CheckSecurityLimitsAndZipBombs,
		},
		{
			"icon-packs.unsafe-paths-metadata-and-reserved-solar",
			CheckUnsafePathsMetadataAndReservedSolar,
		},
		{
			"icon-packs.desktop-over-android-precedence-and-lottie",
			CheckDesktopOverAndroidPrecedenceAndLottie,
		},
		{
			"icon-packs.top-wins-stacking-and-silent-asset-fallthrough",
			CheckTopWinsStackingAndSilentAssetFallthrough,
		},
		{
			"icon-packs.lifecycle-install-update-export-delete-and-bundled",
			CheckLifecycleInstallUpdateExportDeleteAndBundled,
		},
		{
			"icon-packs.settings-persistence-and-startup-pruning",
			CheckSettingsPersistenceAndStartupPruning,
		},
	};
}

} // namespace

int main(int argc, char **argv) {
	auto app = QCoreApplication(argc, argv);
	return Test::NamedChecks::Run(Checks());
}
