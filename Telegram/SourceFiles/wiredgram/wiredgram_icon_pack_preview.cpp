/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_icon_pack_preview.h"

#include "base/flat_set.h"
#include "ui/image/svg_safety.h"
#include "ui/style/style_core_icon_mask_ops.h"

#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtGui/QPainter>
#include <QtSvg/QSvgRenderer>

#include <algorithm>
#include <array>
#include <cmath>

namespace WiredGram::IconPacks {
namespace {

constexpr auto kMinSvgProbeSide = 128;
constexpr auto kMaxSvgProbeSide = 512;
constexpr auto kMinUsernameLength = 4;
constexpr auto kMaxUsernameLength = 32;

constexpr std::array<QLatin1StringView, 24> kCuratedPreviewKeys = {{
	QLatin1StringView("top_bar_search"),
	QLatin1StringView("top_bar_call"),
	QLatin1StringView("chat/input_send"),
	QLatin1StringView("chat/input_smile_face"),
	QLatin1StringView("menu/settings"),
	QLatin1StringView("menu/edit"),
	QLatin1StringView("menu/delete"),
	QLatin1StringView("menu/forward"),
	QLatin1StringView("menu/reply"),
	QLatin1StringView("menu/pin"),
	QLatin1StringView("menu/copy"),
	QLatin1StringView("menu/share"),
	QLatin1StringView("menu/mute"),
	QLatin1StringView("menu/archive"),
	QLatin1StringView("menu/download"),
	QLatin1StringView("menu/info"),
	QLatin1StringView("menu/saved_messages"),
	QLatin1StringView("menu/lock"),
	QLatin1StringView("menu/stickers"),
	QLatin1StringView("menu/palette"),
	QLatin1StringView("settings/account"),
	QLatin1StringView("settings/chat"),
	QLatin1StringView("settings/notifications"),
	QLatin1StringView("settings/folders"),
}};

[[nodiscard]] bool IsAsciiLetter(QChar ch) {
	const auto u = ch.unicode();
	return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z');
}

[[nodiscard]] bool IsUsernameChar(QChar ch) {
	const auto u = ch.unicode();
	return IsAsciiLetter(ch) || (u >= '0' && u <= '9') || (u == '_');
}

[[nodiscard]] QImage MakePreviewBaseCanvas(int targetPx, int devicePixelRatio) {
	const auto dpr = std::max(1, devicePixelRatio);
	const auto side = std::max(1, targetPx) * dpr;
	auto base = QImage(side, side, QImage::Format_ARGB32_Premultiplied);
	base.fill(Qt::white);
	base.setDevicePixelRatio(dpr);
	return base;
}

[[nodiscard]] QImage RenderPreviewSvgMask(
		const QByteArray &bytes,
		const QImage &base) {
	const auto sanitized = Images::SanitizeSvg(bytes);
	if (sanitized.isEmpty()) {
		return QImage();
	}
	auto svg = QSvgRenderer(sanitized);
	if (!svg.isValid()) {
		return QImage();
	}
	auto natural = QSizeF(svg.defaultSize());
	if (natural.isEmpty()) {
		natural = svg.viewBoxF().size();
	}
	if (natural.width() <= 0. || natural.height() <= 0.) {
		return QImage();
	}
	const auto targetLong = std::clamp(
		std::max(base.width(), base.height()) * 4,
		kMinSvgProbeSide,
		kMaxSvgProbeSide);
	const auto scale = double(targetLong)
		/ std::max(natural.width(), natural.height());
	const auto probeSize = QSize(
		std::max(1, int(std::lround(natural.width() * scale))),
		std::max(1, int(std::lround(natural.height() * scale))));
	auto probe = QImage(probeSize, QImage::Format_ARGB32_Premultiplied);
	probe.fill(Qt::transparent);
	{
		auto painter = QPainter(&probe);
		painter.setRenderHint(QPainter::Antialiasing, true);
		painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
		svg.render(&painter, QRectF(0., 0., probeSize.width(), probeSize.height()));
	}
	return style::internal::FitIconMaskToBase(
		probe,
		base,
		style::internal::IconMaskTransformNone);
}

void AppendPlainText(std::vector<AuthorSegment> &out, QStringView chunk) {
	if (chunk.isEmpty()) {
		return;
	}
	if (!out.empty() && !out.back().isMention()) {
		out.back().text.append(chunk);
	} else {
		out.push_back(AuthorSegment{ .text = chunk.toString() });
	}
}

} // namespace

bool IsIconPackDocumentName(
		QStringView documentFileName,
		QStringView localFilePath) {
	if (IsIconPackFileName(documentFileName)) {
		return true;
	}
	if (localFilePath.isEmpty()) {
		return false;
	}
	return IsIconPackFileName(
		QFileInfo(localFilePath.toString()).fileName());
}

ChatDocumentAction DecideChatDocumentAction(
		QStringView documentFileName,
		QStringView localFilePath,
		bool hasCachedBytes,
		bool canDownload) {
	if (!IsIconPackDocumentName(documentFileName, localFilePath)) {
		return ChatDocumentAction::Native;
	}
	if (!localFilePath.isEmpty() || hasCachedBytes) {
		return ChatDocumentAction::OpenInstallDialog;
	}
	return canDownload
		? ChatDocumentAction::StockDownload
		: ChatDocumentAction::Ignore;
}

std::vector<AuthorSegment> ParseAuthorSegments(QStringView author) {
	auto result = std::vector<AuthorSegment>();
	const auto size = int(author.size());
	auto cursor = 0;
	auto plainStart = 0;

	while (cursor < size) {
		if (author.at(cursor) != QLatin1Char('@')) {
			++cursor;
			continue;
		}
		const auto precededByWord = (cursor > 0)
			&& IsUsernameChar(author.at(cursor - 1));
		if (precededByWord || (cursor + 1 >= size)) {
			++cursor;
			continue;
		}
		const auto nameStart = cursor + 1;
		if (!IsAsciiLetter(author.at(nameStart))) {
			++cursor;
			continue;
		}
		auto nameEnd = nameStart;
		while (nameEnd < size && IsUsernameChar(author.at(nameEnd))) {
			++nameEnd;
		}
		const auto nameLen = nameEnd - nameStart;
		if (nameLen < kMinUsernameLength || nameLen > kMaxUsernameLength) {
			cursor = nameEnd;
			continue;
		}

		AppendPlainText(result, author.mid(plainStart, cursor - plainStart));
		const auto username = author.mid(nameStart, nameLen).toString();
		result.push_back(AuthorSegment{
			.text = author.mid(cursor, nameEnd - cursor).toString(),
			.username = username,
		});
		cursor = nameEnd;
		plainStart = cursor;
	}
	AppendPlainText(result, author.mid(plainStart, size - plainStart));
	return result;
}

std::vector<QString> SelectPreviewDesktopKeys(
		const IconPackArchive &archive,
		int maxCount) {
	auto selected = std::vector<QString>();
	if (maxCount <= 0) {
		return selected;
	}
	selected.reserve(std::size_t(maxCount));

	auto usedKeys = base::flat_set<QString>();
	auto usedPayloads = base::flat_set<QByteArray>();

	const auto tryAdd = [&](const QString &key, bool requireUniquePayload) {
		if (int(selected.size()) >= maxCount || usedKeys.contains(key)) {
			return;
		}
		const auto bytes = archive.resolveStaticIcon(key);
		if (bytes.isEmpty()) {
			return;
		}
		if (requireUniquePayload && usedPayloads.contains(bytes)) {
			return;
		}
		usedKeys.emplace(key);
		usedPayloads.emplace(bytes);
		selected.push_back(key);
	};

	for (const auto curated : kCuratedPreviewKeys) {
		tryAdd(QString(curated), true);
		if (int(selected.size()) >= maxCount) {
			return selected;
		}
	}
	for (const auto &key : archive.resolvedDesktopKeys()) {
		tryAdd(key, true);
		if (int(selected.size()) >= maxCount) {
			return selected;
		}
	}
	return selected;
}

QImage RenderPreviewIconMask(
		const QByteArray &assetBytes,
		int targetPx,
		int devicePixelRatio) {
	if (assetBytes.isEmpty() || targetPx <= 0) {
		return QImage();
	}
	const auto base = MakePreviewBaseCanvas(targetPx, devicePixelRatio);
	if (style::internal::LooksLikeSvgIcon(assetBytes)) {
		return RenderPreviewSvgMask(assetBytes, base);
	}
	const auto raster = style::internal::DecodeRasterIcon(assetBytes);
	return raster.isNull()
		? QImage()
		: style::internal::FitIconMaskToBase(
			raster,
			base,
			style::internal::IconMaskTransformNone);
}

QImage TintPreviewIconMask(const QImage &whiteAlphaMask, QColor color) {
	if (whiteAlphaMask.isNull() || !color.isValid()) {
		return QImage();
	}
	auto result = (whiteAlphaMask.format() == QImage::Format_ARGB32_Premultiplied)
		? whiteAlphaMask.copy()
		: whiteAlphaMask.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	const auto width = result.width();
	const auto height = result.height();
	const auto red = color.red();
	const auto green = color.green();
	const auto blue = color.blue();
	const auto colorAlpha = color.alpha();

	for (auto y = 0; y != height; ++y) {
		auto line = reinterpret_cast<QRgb*>(result.scanLine(y));
		for (auto x = 0; x != width; ++x) {
			const auto maskAlpha = qAlpha(line[x]);
			const auto alpha = (maskAlpha * colorAlpha + 127) / 255;
			const auto pr = (red * alpha + 127) / 255;
			const auto pg = (green * alpha + 127) / 255;
			const auto pb = (blue * alpha + 127) / 255;
			line[x] = qRgba(pr, pg, pb, alpha);
		}
	}
	result.setDevicePixelRatio(whiteAlphaMask.devicePixelRatio());
	return result;
}

std::vector<PreviewIconSample> RenderPreviewGridMasks(
		const IconPackArchive &archive,
		int maxCount,
		int targetPx,
		int devicePixelRatio) {
	auto samples = std::vector<PreviewIconSample>();
	if (maxCount <= 0 || targetPx <= 0) {
		return samples;
	}
	samples.reserve(std::size_t(maxCount));

	auto triedKeys = base::flat_set<QString>();
	auto usedPayloads = base::flat_set<QByteArray>();

	const auto tryRender = [&](const QString &key) {
		if (int(samples.size()) >= maxCount || !triedKeys.emplace(key).second) {
			return;
		}
		const auto bytes = archive.resolveStaticIcon(key);
		if (bytes.isEmpty() || usedPayloads.contains(bytes)) {
			return;
		}
		auto mask = RenderPreviewIconMask(bytes, targetPx, devicePixelRatio);
		if (mask.isNull()) {
			return;
		}
		usedPayloads.emplace(bytes);
		samples.push_back(PreviewIconSample{
			.desktopKey = key,
			.whiteAlphaMask = std::move(mask),
		});
	};

	for (const auto curated : kCuratedPreviewKeys) {
		tryRender(QString(curated));
		if (int(samples.size()) >= maxCount) {
			return samples;
		}
	}
	for (const auto &key : archive.resolvedDesktopKeys()) {
		tryRender(key);
		if (int(samples.size()) >= maxCount) {
			return samples;
		}
	}
	return samples;
}

PreparedIconPackInstall PrepareIconPackInstallFromBytes(
		const IconPackManager &manager,
		QByteArray archiveBytes) {
	auto inspection = manager.inspectBytes(archiveBytes);
	if (!inspection.ok()) {
		return PreparedIconPackInstall{
			.errorCode = inspection.errorCode,
			.error = std::move(inspection.error),
		};
	}
	return PreparedIconPackInstall{
		.errorCode = IconPackErrorCode::None,
		.isUpdate = inspection.isUpdate,
		.existingVersion = std::move(inspection.existingVersion),
		.validatedArchiveBytes = std::move(archiveBytes),
		.archive = std::move(inspection.archive),
	};
}

PreparedIconPackInstall PrepareIconPackInstallFromFile(
		const IconPackManager &manager,
		const QString &filePath) {
	if (filePath.isEmpty()) {
		return PreparedIconPackInstall{
			.errorCode = IconPackErrorCode::IoError,
			.error = u"Empty icon pack file path"_q,
		};
	}
	const auto info = QFileInfo(filePath);
	if (!info.exists() || !info.isFile() || !info.isReadable()) {
		return PreparedIconPackInstall{
			.errorCode = IconPackErrorCode::IoError,
			.error = u"Icon pack file is unavailable or unreadable"_q,
		};
	}
	const auto fileSize = info.size();
	if (fileSize <= 0) {
		return PreparedIconPackInstall{
			.errorCode = IconPackErrorCode::EmptyInput,
			.error = u"Icon pack file is empty"_q,
		};
	}
	if (fileSize > qint64(kMaxArchiveBytes)) {
		return PreparedIconPackInstall{
			.errorCode = IconPackErrorCode::ArchiveTooLarge,
			.error = u"Icon pack archive exceeds maximum size limit"_q,
		};
	}

	auto file = QFile(filePath);
	if (!file.open(QIODevice::ReadOnly)) {
		return PreparedIconPackInstall{
			.errorCode = IconPackErrorCode::IoError,
			.error = file.errorString(),
		};
	}
	auto bytes = file.read(qint64(kMaxArchiveBytes) + 1);
	if (file.error() != QFileDevice::NoError) {
		return PreparedIconPackInstall{
			.errorCode = IconPackErrorCode::IoError,
			.error = file.errorString(),
		};
	}
	if (std::size_t(bytes.size()) > kMaxArchiveBytes) {
		return PreparedIconPackInstall{
			.errorCode = IconPackErrorCode::ArchiveTooLarge,
			.error = u"Icon pack archive exceeds maximum size limit"_q,
		};
	}
	return PrepareIconPackInstallFromBytes(manager, std::move(bytes));
}

QString FormatPackSubtitle(const IconPackMetadata &metadata) {
	const auto author = metadata.author.trimmed();
	const auto rawVersion = metadata.version.trimmed();
	const auto version = rawVersion.isEmpty()
		? QString()
		: (rawVersion.startsWith(QLatin1Char('v'), Qt::CaseInsensitive)
			? rawVersion
			: (u"v"_q + rawVersion));
	if (!author.isEmpty() && !version.isEmpty()) {
		return author + u" · "_q + version;
	}
	return !author.isEmpty() ? author : version;
}

PackRowCapabilities PackCapabilitiesFor(const PackSummary &summary) {
	return PackRowCapabilities{
		.toggleable = true,
		.reorderable = true,
		.canPreview = true,
		.canExport = true,
		.canDelete = !summary.bundled,
		.showBundledBadge = summary.bundled,
	};
}

PackRowCapabilities DefaultFallbackRowCapabilities() {
	return PackRowCapabilities{
		.toggleable = false,
		.reorderable = false,
		.canPreview = false,
		.canExport = false,
		.canDelete = false,
		.showBundledBadge = false,
	};
}

std::vector<PackListRow> BuildPackListRows(
		const IconPackManager &manager,
		const QString &defaultTitle,
		const QString &defaultSubtitle) {
	const auto summaries = manager.packs();
	auto rows = std::vector<PackListRow>();
	rows.reserve(summaries.size() + 1);
	for (const auto &summary : summaries) {
		rows.push_back(PackListRow{
			.packId = summary.metadata.packId,
			.title = summary.metadata.packName,
			.subtitle = FormatPackSubtitle(summary.metadata),
			.isDefaultFallback = false,
			.bundled = summary.bundled,
			.enabled = summary.enabled,
			.desktopIconCount = summary.desktopIconCount,
			.lottieOverrideCount = summary.lottieOverrideCount,
			.capabilities = PackCapabilitiesFor(summary),
		});
	}
	rows.push_back(PackListRow{
		.title = defaultTitle,
		.subtitle = defaultSubtitle,
		.isDefaultFallback = true,
		.bundled = false,
		.enabled = true,
		.capabilities = DefaultFallbackRowCapabilities(),
	});
	return rows;
}

bool ApplyPackListDragReorder(
		IconPackManager &manager,
		int fromIndex,
		int toIndex) {
	const auto currentOrder = manager.order();
	const auto count = int(currentOrder.size());
	if (count < 2
		|| fromIndex < 0
		|| fromIndex >= count
		|| toIndex < 0
		|| toIndex >= count
		|| fromIndex == toIndex) {
		return false;
	}
	auto nextOrder = currentOrder;
	nextOrder.move(fromIndex, toIndex);
	return manager.setOrder(nextOrder);
}

QString SuggestedExportFileName(const PackSummary &summary) {
	const auto id = summary.metadata.packId.trimmed();
	return (id.isEmpty() ? u"icon_pack"_q : id) + u".icons"_q;
}

std::vector<PreviewIconSample> RenderRowPreviewStripMasks(
		const IconPackArchive &archive,
		int maxCount,
		int targetPx,
		int devicePixelRatio) {
	return RenderPreviewGridMasks(archive, maxCount, targetPx, devicePixelRatio);
}

} // namespace WiredGram::IconPacks
