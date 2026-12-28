/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_icon_pack_archive.h"

#include "base/flat_set.h"
#include "wiredgram/wiredgram_files.h"
#include "wiredgram/wiredgram_icon_pack_bridge.h"

#include <QtCore/QHash>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QXmlStreamReader>

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>

namespace WiredGram::IconPacks {

struct IconPackArchiveBuilder {
	static IconPackArchive Build(
			IconPackMetadata metadata,
			QString licenseText,
			base::flat_map<QString, QByteArray> desktopStaticIcons,
			base::flat_map<QString, QByteArray> iconsStaticByKey,
			base::flat_map<QString, LottieOverride> desktopLottieOverrides,
			base::flat_map<QString, LottieOverride> iconsLottieOverrides,
			int skippedAssetCount) {
		auto archive = IconPackArchive();
		archive._metadata = std::move(metadata);
		archive._licenseText = std::move(licenseText);
		archive._desktopStaticIcons = std::move(desktopStaticIcons);
		archive._iconsStaticByKey = std::move(iconsStaticByKey);
		archive._desktopLottieOverrides = std::move(desktopLottieOverrides);
		archive._iconsLottieOverrides = std::move(iconsLottieOverrides);
		archive._skippedAssetCount = skippedAssetCount;

		auto resolvedKeys = base::flat_set<QString>();
		for (const auto &[key, _] : archive._desktopStaticIcons) {
			resolvedKeys.emplace(key);
		}
		for (const auto &[key, _] : archive._iconsStaticByKey) {
			if (key.contains(QLatin1Char('/'))) {
				resolvedKeys.emplace(key);
			}
			const auto utf8 = key.toUtf8();
			for (const auto desktopStem : DesktopKeysForAndroidKey(
					std::string_view(utf8.constData(), utf8.size()))) {
				resolvedKeys.emplace(QString::fromUtf8(
					desktopStem.data(),
					int(desktopStem.size())));
			}
		}
		archive._resolvedDesktopKeys.assign(
			resolvedKeys.begin(),
			resolvedKeys.end());

		auto lottieNames = base::flat_set<QString>();
		for (const auto &[name, _] : archive._desktopLottieOverrides) {
			lottieNames.emplace(name);
		}
		for (const auto &[name, _] : archive._iconsLottieOverrides) {
			lottieNames.emplace(name);
		}
		archive._lottieOverrideCount = int(lottieNames.size());
		return archive;
	}
};

namespace {

constexpr auto kZipEocdSignature = uint32(0x06054b50U);
constexpr auto kZipCentralDirSignature = uint32(0x02014b50U);
constexpr auto kZipLocalFileSignature = uint32(0x04034b50U);
constexpr auto kZipMethodStore = uint16(0);
constexpr auto kZipMethodDeflate = uint16(8);
constexpr auto kZipMaxComment = std::size_t(65535);
constexpr auto kZipEocdMinSize = std::size_t(22);
constexpr auto kZipCdMinSize = std::size_t(46);
constexpr auto kZipLfhMinSize = std::size_t(30);
constexpr auto kSvgSniffLimit = 512;
constexpr auto kMaxSvgElements = 100 * 1000;
constexpr auto kMaxSvgNesting = 100;
constexpr auto kMaxPngScanlineBytes = std::size_t(136) * 1024 * 1024;

struct ZipEntryMeta {
	QString path;
	uint16 method = 0;
	uint32 crc = 0;
	uint32 compressedSize = 0;
	uint32 uncompressedSize = 0;
	uint32 localHeaderOffset = 0;
};

[[nodiscard]] uint16 ReadU16Le(const uchar *data) {
	return uint16(data[0]) | (uint16(data[1]) << 8);
}

[[nodiscard]] uint32 ReadU32Le(const uchar *data) {
	return uint32(data[0])
		| (uint32(data[1]) << 8)
		| (uint32(data[2]) << 16)
		| (uint32(data[3]) << 24);
}

[[nodiscard]] uint32 ReadU32Be(const uchar *data) {
	return (uint32(data[0]) << 24)
		| (uint32(data[1]) << 16)
		| (uint32(data[2]) << 8)
		| uint32(data[3]);
}

[[nodiscard]] bool IsAsciiAlpha(char ch) {
	return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
}

[[nodiscard]] bool IsAsciiSpace(char ch) {
	return (ch == ' ') || (ch == '\t') || (ch == '\n') || (ch == '\r');
}

[[nodiscard]] IconPackReadResult MakeError(
		IconPackErrorCode code,
		QString message) {
	return IconPackReadResult{
		.errorCode = code,
		.error = std::move(message),
	};
}

[[nodiscard]] bool ValidateRawArchivePath(
		QByteArrayView rawPath,
		bool allowTrailingSlash,
		QString *error) {
	if (rawPath.isEmpty() || std::size_t(rawPath.size()) > kMaxEntryPathBytes) {
		if (error) {
			*error = u"Archive entry path is empty or too long"_q;
		}
		return false;
	}
	if (rawPath[0] == '/') {
		if (error) {
			*error = u"Archive contains an absolute path"_q;
		}
		return false;
	}
	if (rawPath.size() >= 2 && IsAsciiAlpha(rawPath[0]) && rawPath[1] == ':') {
		if (error) {
			*error = u"Archive contains a drive-qualified path"_q;
		}
		return false;
	}
	for (auto i = qsizetype(0); i != rawPath.size(); ++i) {
		const auto ch = rawPath[i];
		if (ch == '\0') {
			if (error) {
				*error = u"Archive entry path contains a NUL byte"_q;
			}
			return false;
		}
		if (ch == '\\') {
			if (error) {
				*error = u"Archive entry path contains a backslash"_q;
			}
			return false;
		}
	}
	auto start = qsizetype(0);
	while (start < rawPath.size()) {
		auto slash = start;
		while (slash < rawPath.size() && rawPath[slash] != '/') {
			++slash;
		}
		const auto segLen = slash - start;
		if (segLen == 0) {
			const auto isFinalTrailingSlash = allowTrailingSlash
				&& (slash == rawPath.size() - 1);
			if (!isFinalTrailingSlash) {
				if (error) {
					*error = u"Archive entry path contains an empty segment"_q;
				}
				return false;
			}
		} else if (segLen == 2
			&& rawPath[start] == '.'
			&& rawPath[start + 1] == '.') {
			if (error) {
				*error = u"Archive entry path contains parent traversal"_q;
			}
			return false;
		}
		start = slash + 1;
	}
	return true;
}

[[nodiscard]] bool IsMacOsMetadataPath(QStringView path) {
	return (path == u"__MACOSX"_q)
		|| path.startsWith(u"__MACOSX/"_q)
		|| path.contains(u"/__MACOSX/"_q);
}

[[nodiscard]] bool ParseZipCentralDirectory(
		QByteArrayView archiveBytes,
		std::vector<ZipEntryMeta> &entriesOut,
		IconPackErrorCode &errorCode,
		QString &error) {
	entriesOut.clear();
	const auto totalSize = std::size_t(archiveBytes.size());
	if (totalSize < kZipEocdMinSize) {
		errorCode = IconPackErrorCode::InvalidArchive;
		error = u"Archive is too small to be a valid ZIP file"_q;
		return false;
	}
	const auto *raw = reinterpret_cast<const uchar*>(archiveBytes.data());
	const auto minEocdPos = (totalSize > kZipEocdMinSize + kZipMaxComment)
		? (totalSize - kZipEocdMinSize - kZipMaxComment)
		: std::size_t(0);
	auto eocdPos = std::optional<std::size_t>();
	for (auto pos = totalSize - kZipEocdMinSize; ; --pos) {
		if (ReadU32Le(raw + pos) == kZipEocdSignature) {
			const auto commentLen = std::size_t(ReadU16Le(raw + pos + 20));
			if (pos + kZipEocdMinSize + commentLen == totalSize) {
				eocdPos = pos;
				break;
			}
		}
		if (pos == minEocdPos) {
			break;
		}
	}
	if (!eocdPos) {
		errorCode = IconPackErrorCode::InvalidArchive;
		error = u"Missing ZIP end-of-central-directory record"_q;
		return false;
	}

	const auto *eocd = raw + *eocdPos;
	const auto diskNo = ReadU16Le(eocd + 4);
	const auto cdDisk = ReadU16Le(eocd + 6);
	const auto diskEntries = ReadU16Le(eocd + 8);
	const auto totalEntries = ReadU16Le(eocd + 10);
	const auto cdSize = std::size_t(ReadU32Le(eocd + 12));
	const auto cdOffset = std::size_t(ReadU32Le(eocd + 16));

	if (diskNo != 0 || cdDisk != 0 || diskEntries != totalEntries) {
		errorCode = IconPackErrorCode::InvalidArchive;
		error = u"Multi-disk ZIP archives are not supported"_q;
		return false;
	}
	if (totalEntries == 0xFFFFU
		|| cdSize == 0xFFFFFFFFU
		|| cdOffset == 0xFFFFFFFFU) {
		errorCode = IconPackErrorCode::InvalidArchive;
		error = u"ZIP64 icon pack archives are not supported"_q;
		return false;
	}
	if (totalEntries == 0) {
		errorCode = IconPackErrorCode::InvalidArchive;
		error = u"ZIP archive contains no entries"_q;
		return false;
	}
	if (int(totalEntries) > kMaxZipEntries) {
		errorCode = IconPackErrorCode::TooManyEntries;
		error = u"ZIP archive exceeds maximum entry count"_q;
		return false;
	}
	if (cdOffset > *eocdPos || cdSize > (*eocdPos - cdOffset)) {
		errorCode = IconPackErrorCode::InvalidArchive;
		error = u"ZIP central directory bounds are invalid"_q;
		return false;
	}

	const auto cdEnd = cdOffset + cdSize;
	auto cursor = cdOffset;
	auto declaredTotalUncompressed = uint64(0);
	entriesOut.reserve(totalEntries);

	for (auto i = uint16(0); i != totalEntries; ++i) {
		if (cursor + kZipCdMinSize > cdEnd) {
			errorCode = IconPackErrorCode::InvalidArchive;
			error = u"Truncated ZIP central directory header"_q;
			return false;
		}
		const auto *hdr = raw + cursor;
		if (ReadU32Le(hdr) != kZipCentralDirSignature) {
			errorCode = IconPackErrorCode::InvalidArchive;
			error = u"Invalid ZIP central directory signature"_q;
			return false;
		}
		const auto flags = ReadU16Le(hdr + 8);
		const auto method = ReadU16Le(hdr + 10);
		const auto crc = ReadU32Le(hdr + 16);
		const auto compSize = ReadU32Le(hdr + 20);
		const auto uncompSize = ReadU32Le(hdr + 24);
		const auto nameLen = std::size_t(ReadU16Le(hdr + 28));
		const auto extraLen = std::size_t(ReadU16Le(hdr + 30));
		const auto commentLen = std::size_t(ReadU16Le(hdr + 32));
		const auto localOffset = ReadU32Le(hdr + 42);

		if (nameLen + extraLen + commentLen > cdEnd - cursor - kZipCdMinSize) {
			errorCode = IconPackErrorCode::InvalidArchive;
			error = u"Truncated ZIP entry metadata"_q;
			return false;
		}
		if ((flags & 0x0001U) != 0) {
			errorCode = IconPackErrorCode::InvalidArchive;
			error = u"Encrypted ZIP entries are not supported"_q;
			return false;
		}
		if (method != kZipMethodStore && method != kZipMethodDeflate) {
			errorCode = IconPackErrorCode::InvalidArchive;
			error = u"Unsupported ZIP compression method"_q;
			return false;
		}
		if (compSize == 0xFFFFFFFFU
			|| uncompSize == 0xFFFFFFFFU
			|| localOffset == 0xFFFFFFFFU) {
			errorCode = IconPackErrorCode::InvalidArchive;
			error = u"ZIP64 entry fields are not supported"_q;
			return false;
		}

		const auto rawName = QByteArrayView(
			archiveBytes.data() + cursor + kZipCdMinSize,
			qsizetype(nameLen));
		if (!ValidateRawArchivePath(rawName, true, &error)) {
			errorCode = IconPackErrorCode::UnsafePath;
			return false;
		}

		declaredTotalUncompressed += uint64(uncompSize);
		if (declaredTotalUncompressed > uint64(kMaxTotalUncompressedBytes)) {
			errorCode = IconPackErrorCode::UncompressedTooLarge;
			error = u"ZIP archive exceeds maximum total uncompressed size"_q;
			return false;
		}

		cursor += kZipCdMinSize + nameLen + extraLen + commentLen;

		const auto path = QString::fromUtf8(rawName.data(), int(rawName.size()));
		if (path.endsWith(QLatin1Char('/')) || IsMacOsMetadataPath(path)) {
			continue;
		}
		entriesOut.push_back(ZipEntryMeta{
			.path = path,
			.method = method,
			.crc = crc,
			.compressedSize = compSize,
			.uncompressedSize = uncompSize,
			.localHeaderOffset = localOffset,
		});
	}
	return true;
}

[[nodiscard]] bool InflateRawStream(
		const uchar *input,
		std::size_t inputSize,
		std::size_t maxEntryBytes,
		uint64 &totalInflated,
		QByteArray &out,
		IconPackErrorCode oversizeCode,
		IconPackErrorCode &errorCode,
		QString &error) {
	out.clear();
	auto stream = z_stream{};
	if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) {
		errorCode = IconPackErrorCode::InvalidArchive;
		error = u"Failed to initialize zlib inflater"_q;
		return false;
	}
	const auto cleanup = gsl::finally([&] {
		inflateEnd(&stream);
	});

	auto consumed = std::size_t(0);
	auto chunk = std::array<uchar, 16384>{};
	while (true) {
		if (stream.avail_in == 0 && consumed < inputSize) {
			const auto step = std::min<std::size_t>(
				inputSize - consumed,
				std::size_t(std::numeric_limits<uInt>::max()));
			stream.next_in = const_cast<Bytef*>(input + consumed);
			stream.avail_in = static_cast<uInt>(step);
			consumed += step;
		}
		stream.next_out = chunk.data();
		stream.avail_out = static_cast<uInt>(chunk.size());

		const auto status = inflate(&stream, Z_NO_FLUSH);
		const auto produced = chunk.size() - std::size_t(stream.avail_out);
		if (produced > 0) {
			const auto nextEntrySize = std::size_t(out.size()) + produced;
			if (nextEntrySize > maxEntryBytes) {
				errorCode = oversizeCode;
				error = u"Archive entry exceeds maximum uncompressed size"_q;
				return false;
			}
			if (totalInflated + uint64(nextEntrySize)
				> uint64(kMaxTotalUncompressedBytes)) {
				errorCode = IconPackErrorCode::UncompressedTooLarge;
				error = u"Archive exceeds maximum total uncompressed size"_q;
				return false;
			}
			out.append(
				reinterpret_cast<const char*>(chunk.data()),
				qsizetype(produced));
		}
		if (status == Z_STREAM_END) {
			totalInflated += uint64(out.size());
			return true;
		}
		if (status != Z_OK) {
			errorCode = IconPackErrorCode::InvalidArchive;
			error = u"Corrupt deflate stream in ZIP archive"_q;
			return false;
		}
		if (produced == 0 && stream.avail_in == 0 && consumed >= inputSize) {
			errorCode = IconPackErrorCode::InvalidArchive;
			error = u"Truncated deflate stream in ZIP archive"_q;
			return false;
		}
	}
}

[[nodiscard]] bool ExtractZipEntry(
		QByteArrayView archiveBytes,
		const ZipEntryMeta &entry,
		std::size_t maxEntryBytes,
		uint64 &totalInflated,
		QByteArray &out,
		IconPackErrorCode oversizeCode,
		IconPackErrorCode &errorCode,
		QString &error) {
	out.clear();
	if (std::size_t(entry.uncompressedSize) > maxEntryBytes) {
		errorCode = oversizeCode;
		error = u"Archive entry exceeds size limit"_q;
		return false;
	}

	const auto totalSize = std::size_t(archiveBytes.size());
	const auto lfhOffset = std::size_t(entry.localHeaderOffset);
	if (lfhOffset + kZipLfhMinSize > totalSize) {
		errorCode = IconPackErrorCode::InvalidArchive;
		error = u"Invalid ZIP local file header offset"_q;
		return false;
	}
	const auto *raw = reinterpret_cast<const uchar*>(archiveBytes.data());
	const auto *lfh = raw + lfhOffset;
	if (ReadU32Le(lfh) != kZipLocalFileSignature) {
		errorCode = IconPackErrorCode::InvalidArchive;
		error = u"Invalid ZIP local file header signature"_q;
		return false;
	}
	const auto lfhNameLen = std::size_t(ReadU16Le(lfh + 26));
	const auto lfhExtraLen = std::size_t(ReadU16Le(lfh + 28));
	const auto headerBytes = kZipLfhMinSize + lfhNameLen + lfhExtraLen;
	if (headerBytes > totalSize - lfhOffset) {
		errorCode = IconPackErrorCode::InvalidArchive;
		error = u"Truncated ZIP local file header"_q;
		return false;
	}
	const auto dataOffset = lfhOffset + headerBytes;
	if (std::size_t(entry.compressedSize) > totalSize - dataOffset) {
		errorCode = IconPackErrorCode::InvalidArchive;
		error = u"Truncated ZIP entry payload"_q;
		return false;
	}

	if (entry.method == kZipMethodStore) {
		if (entry.compressedSize != entry.uncompressedSize) {
			errorCode = IconPackErrorCode::InvalidArchive;
			error = u"Stored ZIP entry size mismatch"_q;
			return false;
		}
		if (totalInflated + uint64(entry.uncompressedSize)
			> uint64(kMaxTotalUncompressedBytes)) {
			errorCode = IconPackErrorCode::UncompressedTooLarge;
			error = u"Archive exceeds maximum total uncompressed size"_q;
			return false;
		}
		out = QByteArray(
			archiveBytes.data() + dataOffset,
			qsizetype(entry.uncompressedSize));
		totalInflated += uint64(out.size());
	} else {
		if (!InflateRawStream(
				raw + dataOffset,
				std::size_t(entry.compressedSize),
				maxEntryBytes,
				totalInflated,
				out,
				oversizeCode,
				errorCode,
				error)) {
			return false;
		}
		if (uint64(out.size()) != uint64(entry.uncompressedSize)) {
			errorCode = IconPackErrorCode::InvalidArchive;
			error = u"Decompressed ZIP entry size mismatch"_q;
			return false;
		}
	}

	const auto computedCrc = uint32(crc32(
		0L,
		reinterpret_cast<const Bytef*>(out.constData()),
		static_cast<uInt>(out.size())));
	if (computedCrc != entry.crc) {
		errorCode = IconPackErrorCode::InvalidArchive;
		error = u"ZIP entry CRC32 verification failed"_q;
		return false;
	}
	return true;
}

[[nodiscard]] bool LooksLikeSvgBytes(const QByteArray &bytes) {
	const auto limit = std::min(int(bytes.size()), kSvgSniffLimit);
	auto index = 0;
	if (limit >= 3
		&& uchar(bytes[0]) == 0xEF
		&& uchar(bytes[1]) == 0xBB
		&& uchar(bytes[2]) == 0xBF) {
		index = 3;
	}
	while (index < limit && IsAsciiSpace(bytes[index])) {
		++index;
	}
	return (index < limit) && (bytes[index] == '<');
}

[[nodiscard]] bool IsXmlName(QStringView value, const char *expected) {
	return value.compare(QLatin1StringView(expected), Qt::CaseInsensitive) == 0;
}

[[nodiscard]] bool IsDisallowedSvgElement(QStringView name) {
	return IsXmlName(name, "script")
		|| IsXmlName(name, "foreignObject")
		|| IsXmlName(name, "iframe")
		|| IsXmlName(name, "object")
		|| IsXmlName(name, "embed")
		|| IsXmlName(name, "audio")
		|| IsXmlName(name, "video")
		|| IsXmlName(name, "animate")
		|| IsXmlName(name, "animateColor")
		|| IsXmlName(name, "animateMotion")
		|| IsXmlName(name, "animateTransform")
		|| IsXmlName(name, "set")
		|| IsXmlName(name, "marker")
		|| IsXmlName(name, "text")
		|| IsXmlName(name, "textArea");
}

[[nodiscard]] QString TrimAndUnquote(QString value) {
	value = value.trimmed();
	if (value.size() < 2) {
		return value;
	}
	const auto first = value.at(0);
	const auto last = value.at(value.size() - 1);
	if (((first == QLatin1Char('"')) && (last == QLatin1Char('"')))
		|| ((first == QLatin1Char('\'')) && (last == QLatin1Char('\'')))) {
		value = value.mid(1, value.size() - 2).trimmed();
	}
	return value;
}

[[nodiscard]] bool IsAllowedLocalFragmentRef(QString value) {
	value = TrimAndUnquote(std::move(value));
	return !value.isEmpty() && value.startsWith(QLatin1Char('#'));
}

[[nodiscard]] bool DecodeCssHexEscapes(const QString &input, QString &output) {
	output.clear();
	output.reserve(input.size());
	const auto size = int(input.size());
	auto i = 0;
	while (i < size) {
		const auto ch = input.at(i);
		if (ch != QLatin1Char('\\')) {
			output.append(ch);
			++i;
			continue;
		}
		++i;
		auto hexCount = 0;
		const auto hexStart = i;
		while (i < size && hexCount < 6) {
			const auto u = input.at(i).unicode();
			const auto isHex = (u >= '0' && u <= '9')
				|| (u >= 'a' && u <= 'f')
				|| (u >= 'A' && u <= 'F');
			if (!isHex) {
				break;
			}
			++hexCount;
			++i;
		}
		if (hexCount == 0) {
			if (i < size) {
				output.append(input.at(i));
				++i;
			}
			continue;
		}
		auto ok = false;
		const auto code = input.mid(hexStart, hexCount).toUInt(&ok, 16);
		if (!ok || code == 0 || code > 0xFFFFU) {
			return false;
		}
		output.append(QChar(ushort(code)));
		if (i < size && input.at(i).isSpace()) {
			++i;
		}
	}
	return true;
}

[[nodiscard]] bool CheckSafeUrlReferences(const QString &text) {
	auto index = 0;
	while (true) {
		index = text.indexOf(u"url"_q, index, Qt::CaseInsensitive);
		if (index < 0) {
			return true;
		}
		auto start = index + 3;
		while (start < text.size() && text.at(start).isSpace()) {
			++start;
		}
		if (start >= text.size() || text.at(start) != QLatin1Char('(')) {
			index += 3;
			continue;
		}
		++start;
		const auto end = text.indexOf(QLatin1Char(')'), start);
		if (end < 0) {
			return false;
		}
		if (!IsAllowedLocalFragmentRef(text.mid(start, end - start))) {
			return false;
		}
		index = end + 1;
	}
}

[[nodiscard]] bool CheckSafeCssText(const QString &rawCss) {
	auto decoded = QString();
	if (!DecodeCssHexEscapes(rawCss, decoded)) {
		return false;
	}
	if (decoded.contains(u"@import"_q, Qt::CaseInsensitive)
		|| decoded.contains(u"@keyframes"_q, Qt::CaseInsensitive)
		|| decoded.contains(u"animation"_q, Qt::CaseInsensitive)
		|| decoded.contains(u"marker"_q, Qt::CaseInsensitive)) {
		return false;
	}
	return CheckSafeUrlReferences(decoded);
}

[[nodiscard]] bool ValidateSvgBytes(const QByteArray &bytes) {
	auto reader = QXmlStreamReader(bytes);
	reader.setEntityExpansionLimit(0);
	auto sawRoot = false;
	auto depth = 0;
	auto elements = 0;
	auto inStyle = false;
	auto styleText = QString();

	while (!reader.atEnd()) {
		const auto token = reader.readNext();
		if (token == QXmlStreamReader::DTD) {
			return false;
		}
		if (token == QXmlStreamReader::StartElement) {
			const auto name = reader.name();
			if (!sawRoot) {
				if (!IsXmlName(name, "svg")) {
					return false;
				}
				sawRoot = true;
			}
			++depth;
			++elements;
			if (depth > kMaxSvgNesting || elements > kMaxSvgElements) {
				return false;
			}
			if (IsDisallowedSvgElement(name)) {
				return false;
			}
			for (const auto &attr : reader.attributes()) {
				const auto attrName = attr.name();
				const auto attrVal = attr.value().toString();
				if (attrName.startsWith(u"on"_q, Qt::CaseInsensitive)
					|| attrName.startsWith(u"marker"_q, Qt::CaseInsensitive)) {
					return false;
				}
				if (IsXmlName(attrName, "href")) {
					if (!IsAllowedLocalFragmentRef(attrVal)) {
						return false;
					}
				} else if (IsXmlName(attrName, "style")) {
					if (!CheckSafeCssText(attrVal)) {
						return false;
					}
				} else if (attrVal.contains(u"url"_q, Qt::CaseInsensitive)) {
					if (!CheckSafeUrlReferences(attrVal)) {
						return false;
					}
				}
			}
			if (IsXmlName(name, "style")) {
				inStyle = true;
				styleText.clear();
			}
		} else if (token == QXmlStreamReader::Characters && inStyle) {
			styleText.append(reader.text());
		} else if (token == QXmlStreamReader::EndElement) {
			if (inStyle && IsXmlName(reader.name(), "style")) {
				if (!CheckSafeCssText(styleText)) {
					return false;
				}
				inStyle = false;
				styleText.clear();
			}
			if (depth > 0) {
				--depth;
			}
		}
	}
	return sawRoot && !reader.hasError() && depth == 0;
}

[[nodiscard]] bool IsValidPngBitDepth(uchar colorType, uchar bitDepth) {
	switch (colorType) {
	case 0:
		return bitDepth == 1 || bitDepth == 2 || bitDepth == 4
			|| bitDepth == 8 || bitDepth == 16;
	case 2:
	case 4:
	case 6:
		return bitDepth == 8 || bitDepth == 16;
	case 3:
		return bitDepth == 1 || bitDepth == 2 || bitDepth == 4
			|| bitDepth == 8;
	}
	return false;
}

[[nodiscard]] bool ValidatePngBytes(const QByteArray &bytes) {
	static constexpr auto kPngMagic = std::array<uchar, 8>{
		0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A,
	};
	if (bytes.size() < 8 + 12 + 13 + 12) {
		return false;
	}
	const auto *raw = reinterpret_cast<const uchar*>(bytes.constData());
	if (std::memcmp(raw, kPngMagic.data(), kPngMagic.size()) != 0) {
		return false;
	}

	const auto size = std::size_t(bytes.size());
	auto pos = std::size_t(8);
	auto sawIhdr = false;
	auto sawPlte = false;
	auto sawTrns = false;
	auto sawIdat = false;
	auto sawIend = false;
	auto colorType = uchar(0);
	auto idatBytes = QByteArray();

	while (pos < size) {
		if (pos + 12 > size) {
			return false;
		}
		const auto len = std::size_t(ReadU32Be(raw + pos));
		if (len > size - pos - 12) {
			return false;
		}
		const auto *typePtr = raw + pos + 4;
		const auto *dataPtr = raw + pos + 8;
		const auto storedCrc = ReadU32Be(raw + pos + 8 + len);
		const auto computedCrc = uint32(crc32(
			0L,
			typePtr,
			static_cast<uInt>(4 + len)));
		if (computedCrc != storedCrc) {
			return false;
		}

		if (!sawIhdr) {
			if (std::memcmp(typePtr, "IHDR", 4) != 0 || len != 13) {
				return false;
			}
			const auto width = ReadU32Be(dataPtr);
			const auto height = ReadU32Be(dataPtr + 4);
			const auto bitDepth = dataPtr[8];
			colorType = dataPtr[9];
			const auto compression = dataPtr[10];
			const auto filter = dataPtr[11];
			const auto interlace = dataPtr[12];
			if (width == 0
				|| height == 0
				|| width > uint32(kMaxRasterSide)
				|| height > uint32(kMaxRasterSide)
				|| !IsValidPngBitDepth(colorType, bitDepth)
				|| compression != 0
				|| filter != 0
				|| (interlace != 0 && interlace != 1)) {
				return false;
			}
			sawIhdr = true;
		} else if (std::memcmp(typePtr, "PLTE", 4) == 0) {
			if (len == 0 || (len % 3) != 0 || len > 768) {
				return false;
			}
			sawPlte = true;
		} else if (std::memcmp(typePtr, "tRNS", 4) == 0) {
			sawTrns = true;
		} else if (std::memcmp(typePtr, "IDAT", 4) == 0) {
			sawIdat = true;
			idatBytes.append(
				reinterpret_cast<const char*>(dataPtr),
				qsizetype(len));
		} else if (std::memcmp(typePtr, "IEND", 4) == 0) {
			if (len != 0) {
				return false;
			}
			sawIend = true;
			pos += 12 + len;
			break;
		}
		pos += 12 + len;
	}

	if (!sawIhdr || !sawIdat || !sawIend) {
		return false;
	}
	if (colorType == 3 && !sawPlte) {
		return false;
	}
	const auto hasAlpha = (colorType == 4)
		|| (colorType == 6)
		|| (sawTrns && (colorType == 0 || colorType == 2 || colorType == 3));
	if (!hasAlpha) {
		return false;
	}

	auto stream = z_stream{};
	if (inflateInit(&stream) != Z_OK) {
		return false;
	}
	const auto cleanup = gsl::finally([&] {
		inflateEnd(&stream);
	});
	stream.next_in = reinterpret_cast<Bytef*>(idatBytes.data());
	stream.avail_in = static_cast<uInt>(idatBytes.size());
	auto totalOut = std::size_t(0);
	auto chunk = std::array<uchar, 16384>{};
	while (true) {
		stream.next_out = chunk.data();
		stream.avail_out = static_cast<uInt>(chunk.size());
		const auto status = inflate(&stream, Z_NO_FLUSH);
		const auto produced = chunk.size() - std::size_t(stream.avail_out);
		totalOut += produced;
		if (totalOut > kMaxPngScanlineBytes) {
			return false;
		}
		if (status == Z_STREAM_END) {
			return totalOut > 0;
		}
		if (status != Z_OK || (produced == 0 && stream.avail_in == 0)) {
			return false;
		}
	}
}

[[nodiscard]] bool ValidateWebpBytes(const QByteArray &bytes) {
	if (bytes.size() < 20) {
		return false;
	}
	const auto *raw = reinterpret_cast<const uchar*>(bytes.constData());
	if (std::memcmp(raw, "RIFF", 4) != 0
		|| std::memcmp(raw + 8, "WEBP", 4) != 0) {
		return false;
	}
	const auto riffSize = std::size_t(ReadU32Le(raw + 4));
	const auto totalSize = std::size_t(bytes.size());
	if (riffSize < 12 || riffSize + 8 > totalSize) {
		return false;
	}
	const auto riffEnd = 8 + riffSize;
	auto pos = std::size_t(12);
	if (pos + 8 > riffEnd) {
		return false;
	}
	const auto *firstChunk = raw + pos;
	const auto firstLen = std::size_t(ReadU32Le(firstChunk + 4));
	if (pos + 8 + firstLen > riffEnd) {
		return false;
	}
	if (std::memcmp(firstChunk, "VP8L", 4) == 0) {
		if (firstLen < 5 || firstChunk[8] != 0x2FU) {
			return false;
		}
		const auto bits = ReadU32Le(firstChunk + 9);
		const auto width = int(bits & 0x3FFFU) + 1;
		const auto height = int((bits >> 14) & 0x3FFFU) + 1;
		const auto alphaUsed = ((bits >> 28) & 1U) != 0;
		const auto version = (bits >> 29) & 7U;
		return version == 0
			&& alphaUsed
			&& width > 0
			&& height > 0
			&& width <= kMaxRasterSide
			&& height <= kMaxRasterSide;
	}
	if (std::memcmp(firstChunk, "VP8X", 4) == 0) {
		if (firstLen != 10) {
			return false;
		}
		const auto flags = firstChunk[8];
		const auto hasAlphaFlag = (flags & 0x10U) != 0;
		if (!hasAlphaFlag) {
			return false;
		}
		const auto width = int(
			uint32(firstChunk[12])
			| (uint32(firstChunk[13]) << 8)
			| (uint32(firstChunk[14]) << 16)) + 1;
		const auto height = int(
			uint32(firstChunk[15])
			| (uint32(firstChunk[16]) << 8)
			| (uint32(firstChunk[17]) << 16)) + 1;
		if (width <= 0
			|| height <= 0
			|| width > kMaxRasterSide
			|| height > kMaxRasterSide) {
			return false;
		}
		pos += 8 + firstLen + (firstLen & 1U);
		auto sawAlph = false;
		auto sawImage = false;
		while (pos + 8 <= riffEnd) {
			const auto *chunk = raw + pos;
			const auto chunkLen = std::size_t(ReadU32Le(chunk + 4));
			if (pos + 8 + chunkLen > riffEnd) {
				return false;
			}
			if (std::memcmp(chunk, "ALPH", 4) == 0 && chunkLen > 0) {
				sawAlph = true;
			} else if ((std::memcmp(chunk, "VP8 ", 4) == 0
				|| std::memcmp(chunk, "VP8L", 4) == 0)
				&& chunkLen > 0) {
				sawImage = true;
			}
			pos += 8 + chunkLen + (chunkLen & 1U);
		}
		return sawAlph && sawImage;
	}
	return false;
}

[[nodiscard]] bool InflateGzipBounded(
		const QByteArray &gzipBytes,
		std::size_t maxOutputBytes,
		QByteArray &out) {
	out.clear();
	auto stream = z_stream{};
	if (inflateInit2(&stream, 16 + MAX_WBITS) != Z_OK) {
		return false;
	}
	const auto cleanup = gsl::finally([&] {
		inflateEnd(&stream);
	});
	stream.next_in = reinterpret_cast<Bytef*>(
		const_cast<char*>(gzipBytes.constData()));
	stream.avail_in = static_cast<uInt>(gzipBytes.size());

	auto chunk = std::array<uchar, 16384>{};
	while (true) {
		stream.next_out = chunk.data();
		stream.avail_out = static_cast<uInt>(chunk.size());
		const auto status = inflate(&stream, Z_NO_FLUSH);
		const auto produced = chunk.size() - std::size_t(stream.avail_out);
		if (produced > 0) {
			if (std::size_t(out.size()) + produced > maxOutputBytes) {
				return false;
			}
			out.append(
				reinterpret_cast<const char*>(chunk.data()),
				qsizetype(produced));
		}
		if (status == Z_STREAM_END) {
			return true;
		}
		if (status != Z_OK || (produced == 0 && stream.avail_in == 0)) {
			return false;
		}
	}
}

[[nodiscard]] bool LocateMetadataEntry(
		const std::vector<ZipEntryMeta> &entries,
		const ZipEntryMeta *&metadataEntry,
		QString &prefix,
		IconPackErrorCode &errorCode,
		QString &error) {
	metadataEntry = nullptr;
	prefix.clear();

	auto depth1Matches = std::vector<const ZipEntryMeta*>();
	for (const auto &entry : entries) {
		if (entry.path == u"metadata.json"_q) {
			metadataEntry = &entry;
			prefix.clear();
			return true;
		}
		const auto slash = entry.path.indexOf(QLatin1Char('/'));
		if (slash > 0
			&& entry.path.indexOf(QLatin1Char('/'), slash + 1) < 0
			&& entry.path.mid(slash + 1) == u"metadata.json"_q) {
			depth1Matches.push_back(&entry);
		}
	}
	if (depth1Matches.size() == 1) {
		metadataEntry = depth1Matches.front();
		const auto slash = metadataEntry->path.indexOf(QLatin1Char('/'));
		prefix = metadataEntry->path.left(slash + 1);
		return true;
	}
	if (depth1Matches.size() > 1) {
		errorCode = IconPackErrorCode::InvalidMetadata;
		error = u"Archive contains multiple top-level metadata.json files"_q;
		return false;
	}
	errorCode = IconPackErrorCode::MissingMetadata;
	error = u"Archive does not contain metadata.json"_q;
	return false;
}

[[nodiscard]] bool ParseStringMapObject(
		const QJsonValue &value,
		base::flat_map<QString, QString> &out,
		QString &error,
		const QString &fieldName) {
	out.clear();
	if (!value.isObject()) {
		error = fieldName + u" must be a JSON object"_q;
		return false;
	}
	const auto obj = value.toObject();
	for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
		if (!it.value().isString()) {
			error = fieldName + u" entries must map string keys to string paths"_q;
			return false;
		}
		const auto key = it.key().trimmed();
		const auto target = it.value().toString().trimmed();
		if (key.isEmpty() || target.isEmpty()) {
			error = fieldName + u" contains an empty key or path"_q;
			return false;
		}
		out.emplace(key, target);
	}
	return true;
}

[[nodiscard]] bool ValidateMetadataTargetPath(
		const QString &rawTarget,
		QString &normalizedRel,
		QString &error) {
	const auto utf8 = rawTarget.toUtf8();
	if (!ValidateRawArchivePath(
			QByteArrayView(utf8.constData(), utf8.size()),
			false,
			&error)) {
		return false;
	}
	normalizedRel = rawTarget;
	while (normalizedRel.startsWith(u"./"_q)) {
		normalizedRel = normalizedRel.mid(2);
	}
	if (normalizedRel.isEmpty()) {
		error = u"Asset target path is empty"_q;
		return false;
	}
	return true;
}

[[nodiscard]] bool HasKnownAssetExtension(QStringView path) {
	for (const auto &ext : {
			u".svg"_q,
			u".png"_q,
			u".webp"_q,
			u".json"_q,
			u".tgs"_q,
		}) {
		if (path.endsWith(ext, Qt::CaseInsensitive)) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] bool LooksLikeLottieExtension(QStringView path) {
	return path.endsWith(u".json"_q, Qt::CaseInsensitive)
		|| path.endsWith(u".tgs"_q, Qt::CaseInsensitive);
}

[[nodiscard]] const ZipEntryMeta *ResolveArchiveEntry(
		const base::flat_map<QString, const ZipEntryMeta*> &entryMap,
		const QString &prefix,
		const QString &relPath,
		bool preferLottieExtensions) {
	const auto findExact = [&](const QString &candidate) -> const ZipEntryMeta* {
		const auto it = entryMap.find(candidate);
		return (it != entryMap.end()) ? it->second : nullptr;
	};
	if (const auto *direct = findExact(prefix + relPath)) {
		return direct;
	}
	const auto hasIconsPrefix = relPath.startsWith(u"icons/"_q);
	if (!hasIconsPrefix) {
		if (const auto *inIcons = findExact(prefix + u"icons/"_q + relPath)) {
			return inIcons;
		}
	}
	if (HasKnownAssetExtension(relPath)) {
		return nullptr;
	}
	const auto staticExts = std::array<const char *, 3>{
		".svg", ".png", ".webp",
	};
	const auto lottieExts = std::array<const char *, 5>{
		".json", ".tgs", ".svg", ".png", ".webp",
	};
	const auto tryList = [&](const auto &exts) -> const ZipEntryMeta* {
		for (const auto ext : exts) {
			const auto suffix = QString::fromLatin1(ext);
			if (const auto *found = findExact(prefix + relPath + suffix)) {
				return found;
			}
			if (!hasIconsPrefix) {
				if (const auto *found = findExact(
						prefix + u"icons/"_q + relPath + suffix)) {
					return found;
				}
			}
		}
		return nullptr;
	};
	return preferLottieExtensions ? tryList(lottieExts) : tryList(staticExts);
}

enum class CachedAssetState {
	ValidStatic,
	ValidLottie,
	TooLarge,
	Invalid,
};

struct CachedAsset {
	CachedAssetState state = CachedAssetState::Invalid;
	QByteArray bytes;
};

} // namespace

bool IsIconPackFileName(QStringView fileName) {
	return fileName.trimmed().endsWith(u".icons"_q, Qt::CaseInsensitive);
}

bool IsReservedPackId(QStringView packId) {
	return packId.compare(kBundledSolarPackId, Qt::CaseInsensitive) == 0;
}

bool IsValidPackId(QStringView packId) {
	if (packId.isEmpty() || packId.size() > kMaxPackIdLength) {
		return false;
	}
	if (packId.front() == QLatin1Char('.') || packId.contains(u".."_q)) {
		return false;
	}
	for (const auto ch : packId) {
		const auto u = ch.unicode();
		const auto ok = (u >= 'a' && u <= 'z')
			|| (u >= 'A' && u <= 'Z')
			|| (u >= '0' && u <= '9')
			|| (u == '.')
			|| (u == '_')
			|| (u == '-');
		if (!ok) {
			return false;
		}
	}
	return true;
}

bool ValidateStaticIconBytes(const QByteArray &bytes) {
	if (bytes.isEmpty() || std::size_t(bytes.size()) > kMaxStaticIconBytes) {
		return false;
	}
	if (LooksLikeSvgBytes(bytes)) {
		return ValidateSvgBytes(bytes);
	}
	if (bytes.size() >= 8 && uchar(bytes[0]) == 0x89 && bytes[1] == 'P') {
		return ValidatePngBytes(bytes);
	}
	if (bytes.size() >= 12
		&& std::memcmp(bytes.constData(), "RIFF", 4) == 0) {
		return ValidateWebpBytes(bytes);
	}
	return false;
}

bool ValidateLottieAnimationBytes(const QByteArray &bytes) {
	if (bytes.isEmpty() || std::size_t(bytes.size()) > kMaxLottieBytes) {
		return false;
	}
	auto jsonBytes = bytes;
	if (bytes.size() >= 2
		&& uchar(bytes[0]) == 0x1FU
		&& uchar(bytes[1]) == 0x8BU) {
		if (!InflateGzipBounded(bytes, kMaxLottieBytes, jsonBytes)) {
			return false;
		}
	}
	auto parseError = QJsonParseError();
	const auto doc = QJsonDocument::fromJson(jsonBytes, &parseError);
	if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
		return false;
	}
	const auto root = doc.object();
	return root.value(u"layers"_q).isArray();
}

QByteArray IconPackArchive::resolveStaticIcon(QStringView desktopKey) const {
	const auto normalized = NormalizeDesktopIconKey(desktopKey);
	if (normalized.isEmpty()) {
		return QByteArray();
	}
	if (const auto it = _desktopStaticIcons.find(normalized)
		; it != _desktopStaticIcons.end()) {
		return it->second;
	}
	if (normalized.contains(QLatin1Char('/'))) {
		if (const auto it = _iconsStaticByKey.find(normalized)
			; it != _iconsStaticByKey.end()) {
			return it->second;
		}
	}
	const auto utf8 = normalized.toUtf8();
	const auto candidates = AndroidKeysForDesktopKey(
		std::string_view(utf8.constData(), utf8.size()));
	for (const auto androidKey : candidates) {
		const auto lookup = QString::fromUtf8(
			androidKey.data(),
			int(androidKey.size()));
		if (const auto it = _iconsStaticByKey.find(lookup)
			; it != _iconsStaticByKey.end()) {
			return it->second;
		}
	}
	return QByteArray();
}

std::optional<LottieOverride> IconPackArchive::resolveLottie(
		QStringView lottieKey) const {
	const auto normalized = NormalizeLottieKey(lottieKey);
	if (normalized.isEmpty()) {
		return std::nullopt;
	}
	const auto lookupExact = [&](const QString &key)
	-> std::optional<LottieOverride> {
		if (const auto it = _desktopLottieOverrides.find(key)
			; it != _desktopLottieOverrides.end()) {
			return it->second;
		}
		if (const auto it = _iconsLottieOverrides.find(key)
			; it != _iconsLottieOverrides.end()) {
			return it->second;
		}
		return std::nullopt;
	};
	if (auto direct = lookupExact(normalized)) {
		return direct;
	}
	if (const auto slash = normalized.lastIndexOf(QLatin1Char('/'))
		; slash >= 0 && slash + 1 < normalized.size()) {
		if (auto byBasename = lookupExact(normalized.mid(slash + 1))) {
			return byBasename;
		}
	}
	const auto utf8 = normalized.toUtf8();
	const auto candidates = AndroidLottieKeysForDesktopKey(
		std::string_view(utf8.constData(), utf8.size()));
	for (const auto androidKey : candidates) {
		if (auto bridged = lookupExact(QString::fromUtf8(
				androidKey.data(),
				int(androidKey.size())))) {
			return bridged;
		}
	}
	return std::nullopt;
}

IconPackReadResult ReadIconPackArchive(
		QByteArrayView archiveBytes,
		const IconPackReadOptions &options) {
	if (archiveBytes.isEmpty()) {
		return MakeError(
			IconPackErrorCode::EmptyInput,
			u"Icon pack archive is empty"_q);
	}
	if (std::size_t(archiveBytes.size()) > kMaxArchiveBytes) {
		return MakeError(
			IconPackErrorCode::ArchiveTooLarge,
			u"Icon pack archive exceeds 32 MiB size limit"_q);
	}

	auto entries = std::vector<ZipEntryMeta>();
	auto errorCode = IconPackErrorCode::None;
	auto error = QString();
	if (!ParseZipCentralDirectory(archiveBytes, entries, errorCode, error)) {
		return MakeError(errorCode, std::move(error));
	}

	const ZipEntryMeta *metadataEntry = nullptr;
	auto prefix = QString();
	if (!LocateMetadataEntry(entries, metadataEntry, prefix, errorCode, error)) {
		return MakeError(errorCode, std::move(error));
	}

	auto totalInflated = uint64(0);
	auto metadataBytes = QByteArray();
	if (!ExtractZipEntry(
			archiveBytes,
			*metadataEntry,
			kMaxMetadataBytes,
			totalInflated,
			metadataBytes,
			IconPackErrorCode::MetadataTooLarge,
			errorCode,
			error)) {
		return MakeError(errorCode, std::move(error));
	}

	auto parseError = QJsonParseError();
	const auto doc = QJsonDocument::fromJson(metadataBytes, &parseError);
	if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
		return MakeError(
			IconPackErrorCode::InvalidMetadata,
			u"metadata.json is not a valid JSON object"_q);
	}
	const auto root = doc.object();
	const auto packIdVal = root.value(u"packId"_q);
	if (!packIdVal.isString()) {
		return MakeError(
			IconPackErrorCode::InvalidMetadata,
			u"metadata.json is missing required string field packId"_q);
	}
	const auto packId = packIdVal.toString();
	if (!IsValidPackId(packId)) {
		return MakeError(
			IconPackErrorCode::InvalidMetadata,
			u"metadata.json packId is invalid"_q);
	}
	if (!options.allowReservedPackId && IsReservedPackId(packId)) {
		return MakeError(
			IconPackErrorCode::ReservedPackId,
			u"packId 'solar' is reserved for the bundled Solar icon pack"_q);
	}

	const auto packNameVal = root.value(u"packName"_q);
	if (!packNameVal.isString()) {
		return MakeError(
			IconPackErrorCode::InvalidMetadata,
			u"metadata.json is missing required string field packName"_q);
	}
	const auto packName = packNameVal.toString().trimmed();
	if (packName.isEmpty() || packName.size() > kMaxPackNameLength) {
		return MakeError(
			IconPackErrorCode::InvalidMetadata,
			u"metadata.json packName must be 1..64 non-blank characters"_q);
	}

	auto author = QString();
	if (const auto authorIt = root.constFind(u"author"_q)
		; authorIt != root.constEnd() && !authorIt.value().isNull()) {
		if (!authorIt.value().isString()) {
			return MakeError(
				IconPackErrorCode::InvalidMetadata,
				u"metadata.json author must be a string"_q);
		}
		author = authorIt.value().toString().trimmed();
		if (author.size() > kMaxAuthorLength) {
			author.truncate(kMaxAuthorLength);
		}
	}

	auto version = QString();
	if (const auto versionIt = root.constFind(u"version"_q)
		; versionIt != root.constEnd() && !versionIt.value().isNull()) {
		if (!versionIt.value().isString()) {
			return MakeError(
				IconPackErrorCode::InvalidMetadata,
				u"metadata.json version must be a string"_q);
		}
		version = versionIt.value().toString().trimmed();
		if (version.size() > kMaxVersionLength) {
			version.truncate(kMaxVersionLength);
		}
	}

	const auto readOptionalMetadataString = [&](
			QLatin1StringView field,
			int maxLength,
			QString &outValue) -> bool {
		const auto it = root.constFind(QString(field));
		if (it == root.constEnd() || it.value().isNull()) {
			return true;
		}
		if (!it.value().isString()) {
			return false;
		}
		outValue = it.value().toString().trimmed();
		if (outValue.size() > maxLength) {
			outValue.truncate(maxLength);
		}
		return true;
	};

	auto license = QString();
	if (!readOptionalMetadataString(
			QLatin1StringView("license"),
			kMaxLicenseLength,
			license)) {
		return MakeError(
			IconPackErrorCode::InvalidMetadata,
			u"metadata.json license must be a string"_q);
	}
	auto licenseUrl = QString();
	if (!readOptionalMetadataString(
			QLatin1StringView("licenseUrl"),
			kMaxLicenseUrlLength,
			licenseUrl)) {
		return MakeError(
			IconPackErrorCode::InvalidMetadata,
			u"metadata.json licenseUrl must be a string"_q);
	}
	auto attribution = QString();
	if (!readOptionalMetadataString(
			QLatin1StringView("attribution"),
			kMaxAttributionLength,
			attribution)) {
		return MakeError(
			IconPackErrorCode::InvalidMetadata,
			u"metadata.json attribution must be a string"_q);
	}

	auto rawIcons = base::flat_map<QString, QString>();
	auto rawDesktop = base::flat_map<QString, QString>();
	if (const auto iconsIt = root.constFind(u"icons"_q)
		; iconsIt != root.constEnd() && !iconsIt.value().isNull()) {
		if (!ParseStringMapObject(
				iconsIt.value(),
				rawIcons,
				error,
				u"icons"_q)) {
			return MakeError(IconPackErrorCode::InvalidMetadata, std::move(error));
		}
	}
	if (const auto desktopIt = root.constFind(u"desktop"_q)
		; desktopIt != root.constEnd() && !desktopIt.value().isNull()) {
		if (!ParseStringMapObject(
				desktopIt.value(),
				rawDesktop,
				error,
				u"desktop"_q)) {
			return MakeError(IconPackErrorCode::InvalidMetadata, std::move(error));
		}
	}
	if (rawIcons.empty() && rawDesktop.empty()) {
		return MakeError(
			IconPackErrorCode::InvalidMetadata,
			u"metadata.json must define at least one entry in icons or desktop"_q);
	}

	auto entryMap = base::flat_map<QString, const ZipEntryMeta*>();
	for (const auto &entry : entries) {
		entryMap.emplace(entry.path, &entry);
	}

	auto licenseText = QString();
	if (const auto licenseIt = entryMap.find(prefix + u"LICENSE.txt"_q)
		; licenseIt != entryMap.end()) {
		auto licenseBytes = QByteArray();
		auto licenseErrCode = IconPackErrorCode::None;
		auto licenseErr = QString();
		if (ExtractZipEntry(
				archiveBytes,
				*licenseIt->second,
				kMaxMetadataBytes,
				totalInflated,
				licenseBytes,
				IconPackErrorCode::MetadataTooLarge,
				licenseErrCode,
				licenseErr)) {
			licenseText = QString::fromUtf8(licenseBytes);
		} else if (licenseErrCode == IconPackErrorCode::UncompressedTooLarge) {
			return MakeError(licenseErrCode, std::move(licenseErr));
		}
	}

	auto staticCache = base::flat_map<QString, CachedAsset>();
	auto lottieCache = base::flat_map<QString, CachedAsset>();
	auto skippedCount = 0;
	auto sawOversizedAsset = false;

	const auto loadStaticAsset = [&](
			const ZipEntryMeta *entry,
			QByteArray &outBytes,
			IconPackErrorCode &fatalCode,
			QString &fatalError) -> bool {
		if (!entry) {
			return false;
		}
		if (const auto it = staticCache.find(entry->path)
			; it != staticCache.end()) {
			if (it->second.state == CachedAssetState::ValidStatic) {
				outBytes = it->second.bytes;
				return true;
			}
			if (it->second.state == CachedAssetState::TooLarge) {
				sawOversizedAsset = true;
			}
			return false;
		}
		auto bytes = QByteArray();
		auto extractCode = IconPackErrorCode::None;
		auto extractErr = QString();
		if (!ExtractZipEntry(
				archiveBytes,
				*entry,
				kMaxStaticIconBytes,
				totalInflated,
				bytes,
				IconPackErrorCode::AssetTooLarge,
				extractCode,
				extractErr)) {
			if (extractCode == IconPackErrorCode::UncompressedTooLarge) {
				fatalCode = extractCode;
				fatalError = std::move(extractErr);
				return false;
			}
			if (extractCode == IconPackErrorCode::AssetTooLarge) {
				sawOversizedAsset = true;
				staticCache.emplace(
					entry->path,
					CachedAsset{ .state = CachedAssetState::TooLarge });
			} else {
				staticCache.emplace(
					entry->path,
					CachedAsset{ .state = CachedAssetState::Invalid });
			}
			return false;
		}
		const auto valid = ValidateStaticIconBytes(bytes)
			&& (!options.staticAssetValidator
				|| options.staticAssetValidator(bytes));
		if (!valid) {
			staticCache.emplace(
				entry->path,
				CachedAsset{ .state = CachedAssetState::Invalid });
			return false;
		}
		outBytes = bytes;
		staticCache.emplace(
			entry->path,
			CachedAsset{
				.state = CachedAssetState::ValidStatic,
				.bytes = std::move(bytes),
			});
		return true;
	};

	const auto loadLottieAsset = [&](
			const ZipEntryMeta *entry,
			QByteArray &outBytes,
			IconPackErrorCode &fatalCode,
			QString &fatalError) -> bool {
		if (!entry) {
			return false;
		}
		if (const auto it = lottieCache.find(entry->path)
			; it != lottieCache.end()) {
			if (it->second.state == CachedAssetState::ValidLottie) {
				outBytes = it->second.bytes;
				return true;
			}
			if (it->second.state == CachedAssetState::TooLarge) {
				sawOversizedAsset = true;
			}
			return false;
		}
		auto bytes = QByteArray();
		auto extractCode = IconPackErrorCode::None;
		auto extractErr = QString();
		if (!ExtractZipEntry(
				archiveBytes,
				*entry,
				kMaxLottieBytes,
				totalInflated,
				bytes,
				IconPackErrorCode::AssetTooLarge,
				extractCode,
				extractErr)) {
			if (extractCode == IconPackErrorCode::UncompressedTooLarge) {
				fatalCode = extractCode;
				fatalError = std::move(extractErr);
				return false;
			}
			if (extractCode == IconPackErrorCode::AssetTooLarge) {
				sawOversizedAsset = true;
				lottieCache.emplace(
					entry->path,
					CachedAsset{ .state = CachedAssetState::TooLarge });
			} else {
				lottieCache.emplace(
					entry->path,
					CachedAsset{ .state = CachedAssetState::Invalid });
			}
			return false;
		}
		if (!ValidateLottieAnimationBytes(bytes)) {
			lottieCache.emplace(
				entry->path,
				CachedAsset{ .state = CachedAssetState::Invalid });
			return false;
		}
		outBytes = bytes;
		lottieCache.emplace(
			entry->path,
			CachedAsset{
				.state = CachedAssetState::ValidLottie,
				.bytes = std::move(bytes),
			});
		return true;
	};

	auto desktopStatic = base::flat_map<QString, QByteArray>();
	auto iconsStatic = base::flat_map<QString, QByteArray>();
	auto desktopLottieAnim = base::flat_map<QString, QByteArray>();
	auto iconsLottieAnim = base::flat_map<QString, QByteArray>();
	auto desktopLottieFrames
		= base::flat_map<QString, std::vector<LottieStaticKeyframe>>();
	auto iconsLottieFrames
		= base::flat_map<QString, std::vector<LottieStaticKeyframe>>();

	const auto processTable = [&](
			const base::flat_map<QString, QString> &rawMap,
			bool isDesktopTable,
			IconPackErrorCode &fatalCode,
			QString &fatalError) -> bool {
		auto &staticTarget = isDesktopTable ? desktopStatic : iconsStatic;
		auto &lottieAnimTarget
			= isDesktopTable ? desktopLottieAnim : iconsLottieAnim;
		auto &lottieFramesTarget
			= isDesktopTable ? desktopLottieFrames : iconsLottieFrames;

		for (const auto &[rawKey, rawTarget] : rawMap) {
			auto relPath = QString();
			auto pathErr = QString();
			if (!ValidateMetadataTargetPath(rawTarget, relPath, pathErr)) {
				fatalCode = IconPackErrorCode::UnsafePath;
				fatalError = std::move(pathErr);
				return false;
			}
			if (rawKey.startsWith(u"lottie:"_q, Qt::CaseInsensitive)) {
				const auto parsed = ParseLottieMetadataKey(rawKey);
				if (!parsed) {
					++skippedCount;
					continue;
				}
				const auto wantsStaticFrame = parsed->frame.has_value();
				const auto *entry = ResolveArchiveEntry(
					entryMap,
					prefix,
					relPath,
					!wantsStaticFrame);
				if (!entry) {
					++skippedCount;
					continue;
				}
				if (wantsStaticFrame) {
					auto assetBytes = QByteArray();
					if (!loadStaticAsset(
							entry,
							assetBytes,
							fatalCode,
							fatalError)) {
						if (fatalCode != IconPackErrorCode::None) {
							return false;
						}
						++skippedCount;
						continue;
					}
					lottieFramesTarget[parsed->name].push_back(
						LottieStaticKeyframe{
							.frame = *parsed->frame,
							.assetBytes = std::move(assetBytes),
						});
				} else if (LooksLikeLottieExtension(entry->path)) {
					auto assetBytes = QByteArray();
					if (!loadLottieAsset(
							entry,
							assetBytes,
							fatalCode,
							fatalError)) {
						if (fatalCode != IconPackErrorCode::None) {
							return false;
						}
						++skippedCount;
						continue;
					}
					lottieAnimTarget.emplace(parsed->name, std::move(assetBytes));
				} else {
					auto assetBytes = QByteArray();
					if (loadStaticAsset(
							entry,
							assetBytes,
							fatalCode,
							fatalError)) {
						lottieFramesTarget[parsed->name].push_back(
							LottieStaticKeyframe{
								.frame = 0,
								.assetBytes = std::move(assetBytes),
							});
					} else {
						if (fatalCode != IconPackErrorCode::None) {
							return false;
						}
						if (loadLottieAsset(
								entry,
								assetBytes,
								fatalCode,
								fatalError)) {
							lottieAnimTarget.emplace(
								parsed->name,
								std::move(assetBytes));
						} else {
							if (fatalCode != IconPackErrorCode::None) {
								return false;
							}
							++skippedCount;
						}
					}
				}
				continue;
			}

			const auto *entry = ResolveArchiveEntry(
				entryMap,
				prefix,
				relPath,
				false);
			auto assetBytes = QByteArray();
			if (!loadStaticAsset(entry, assetBytes, fatalCode, fatalError)) {
				if (fatalCode != IconPackErrorCode::None) {
					return false;
				}
				++skippedCount;
				continue;
			}
			const auto normalizedKey = (isDesktopTable
				|| rawKey.contains(QLatin1Char('/')))
				? NormalizeDesktopIconKey(rawKey)
				: rawKey;
			if (normalizedKey.isEmpty()) {
				++skippedCount;
				continue;
			}
			staticTarget.emplace(normalizedKey, std::move(assetBytes));
		}
		return true;
	};

	auto fatalCode = IconPackErrorCode::None;
	auto fatalError = QString();
	if (!processTable(rawDesktop, true, fatalCode, fatalError)
		|| !processTable(rawIcons, false, fatalCode, fatalError)) {
		return MakeError(fatalCode, std::move(fatalError));
	}

	const auto finalizeLottie = [](
			base::flat_map<QString, QByteArray> &anims,
			base::flat_map<QString, std::vector<LottieStaticKeyframe>> &frames) {
		auto out = base::flat_map<QString, LottieOverride>();
		for (auto &[name, bytes] : anims) {
			out.emplace(name, LottieOverride{
				.kind = LottieOverrideKind::Animation,
				.animationBytes = std::move(bytes),
			});
		}
		for (auto &[name, keyframes] : frames) {
			if (out.contains(name) || keyframes.empty()) {
				continue;
			}
			std::sort(
				keyframes.begin(),
				keyframes.end(),
				[](const LottieStaticKeyframe &a, const LottieStaticKeyframe &b) {
					return a.frame < b.frame;
				});
			keyframes.erase(
				std::unique(
					keyframes.begin(),
					keyframes.end(),
					[](const LottieStaticKeyframe &a,
						const LottieStaticKeyframe &b) {
						return a.frame == b.frame;
					}),
				keyframes.end());
			out.emplace(name, LottieOverride{
				.kind = LottieOverrideKind::StaticKeyframes,
				.keyframes = std::move(keyframes),
			});
		}
		return out;
	};

	auto desktopLottie = finalizeLottie(desktopLottieAnim, desktopLottieFrames);
	auto iconsLottie = finalizeLottie(iconsLottieAnim, iconsLottieFrames);

	auto archive = IconPackArchiveBuilder::Build(
		IconPackMetadata{
			.packId = packId,
			.packName = packName,
			.author = author,
			.version = version,
			.license = license,
			.licenseUrl = licenseUrl,
			.attribution = attribution,
		},
		std::move(licenseText),
		std::move(desktopStatic),
		std::move(iconsStatic),
		std::move(desktopLottie),
		std::move(iconsLottie),
		skippedCount);

	if (archive.empty()) {
		if (sawOversizedAsset) {
			return MakeError(
				IconPackErrorCode::AssetTooLarge,
				u"Icon pack assets exceed maximum per-asset size limits"_q);
		}
		return MakeError(
			IconPackErrorCode::NoValidAssets,
			u"Icon pack contains no valid icon or animation overrides"_q);
	}

	return IconPackReadResult{
		.errorCode = IconPackErrorCode::None,
		.archive = std::move(archive),
	};
}

IconPackReadResult ReadIconPackFile(
		const QString &filePath,
		const IconPackReadOptions &options) {
	auto bytes = QByteArray();
	auto readError = QString();
	if (!ReadFileBytes(filePath, bytes, &readError)) {
		return MakeError(IconPackErrorCode::IoError, std::move(readError));
	}
	return ReadIconPackArchive(bytes, options);
}

} // namespace WiredGram::IconPacks
