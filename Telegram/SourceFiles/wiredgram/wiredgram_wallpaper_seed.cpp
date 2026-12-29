/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_wallpaper_seed.h"

#include "base/algorithm.h"
#include "wiredgram/wiredgram_os_appearance.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QRegularExpression>
#include <QtCore/QSize>
#include <QtCore/QUrl>
#include <QtGui/QImage>
#include <QtGui/QImageReader>

#include <rpl/never.h>

#include <algorithm>
#include <array>
#include <unordered_map>

namespace WiredGram::MaterialYou {
namespace {

struct KdeContainmentInfo {
	QString plugin;
	QString wallpaperPlugin;
	int lastScreen = -1;
	int formFactor = -1;
};

struct KdeWallpaperCandidate {
	QString containmentId;
	QString wallpaperPlugin;
	QString imagePath;
};

[[nodiscard]] bool IsSupportedPackageImageExtension(const QString &suffix) {
	static const auto kExtensions = std::array{
		u"png"_q,
		u"jpg"_q,
		u"jpeg"_q,
		u"webp"_q,
		u"bmp"_q,
		u"avif"_q,
		u"jxl"_q,
	};
	const auto lower = suffix.toLower();
	for (const auto &ext : kExtensions) {
		if (lower == ext) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] int64 ResolutionScoreForFilename(const QString &baseName) {
	static const auto kPattern = QRegularExpression(u"^(\\d+)x(\\d+)$"_q);
	const auto match = kPattern.match(baseName);
	if (!match.hasMatch()) {
		return -1;
	}
	auto okW = false;
	auto okH = false;
	const auto w = match.captured(1).toLongLong(&okW);
	const auto h = match.captured(2).toLongLong(&okH);
	return (okW && okH && w > 0 && h > 0) ? (w * h) : -1;
}

[[nodiscard]] std::optional<QString> PickImageFromDirectory(
		const QString &dirPath) {
	const auto dir = QDir(dirPath);
	if (!dir.exists()) {
		return std::nullopt;
	}
	const auto entries = dir.entryInfoList(
		QDir::Files | QDir::Readable | QDir::NoDotAndDotDot,
		QDir::Name);
	auto bestPath = QString();
	auto bestScore = int64(-2);
	for (const auto &info : entries) {
		if (!IsSupportedPackageImageExtension(info.suffix())) {
			continue;
		}
		const auto score = ResolutionScoreForFilename(info.completeBaseName());
		if (bestPath.isEmpty() || score > bestScore) {
			bestScore = score;
			bestPath = info.absoluteFilePath();
		}
	}
	return bestPath.isEmpty()
		? std::nullopt
		: std::optional<QString>(bestPath);
}

[[nodiscard]] std::vector<QString> ParseBracketGroups(QStringView header) {
	auto groups = std::vector<QString>();
	auto pos = qsizetype(0);
	while (pos < header.size()) {
		if (header[pos] != u'[') {
			return {};
		}
		const auto close = header.indexOf(u']', pos + 1);
		if (close < 0) {
			return {};
		}
		groups.push_back(header.mid(pos + 1, close - pos - 1).toString());
		pos = close + 1;
	}
	return groups;
}

[[nodiscard]] int ScoreKdeCandidate(
		const KdeWallpaperCandidate &candidate,
		const std::unordered_map<QString, KdeContainmentInfo> &containments) {
	auto score = 0;
	const auto it = containments.find(candidate.containmentId);
	if (it != containments.end()) {
		const auto &info = it->second;
		const auto isDesktopPlugin = (info.plugin == u"org.kde.plasma.folder"_q)
			|| (info.plugin == u"org.kde.desktopcontainment"_q)
			|| (info.formFactor == 0);
		if (isDesktopPlugin) {
			score += 100;
		}
		if (info.lastScreen == 0) {
			score += 40;
		} else if (info.lastScreen > 0) {
			score += 10;
		}
		if (!info.wallpaperPlugin.isEmpty()
			&& info.wallpaperPlugin == candidate.wallpaperPlugin) {
			score += 20;
		}
	}
	if (candidate.wallpaperPlugin == u"org.kde.image"_q) {
		score += 5;
	}
	return score;
}

} // namespace

std::optional<QString> ParseWallpaperUriOrPath(QStringView raw) {
	auto text = raw.trimmed().toString();
	if (text.size() >= 2) {
		const auto first = text.front();
		const auto last = text.back();
		if ((first == u'\'' && last == u'\'')
			|| (first == u'"' && last == u'"')) {
			text = text.mid(1, text.size() - 2).trimmed();
		}
	}
	if (text.isEmpty() || text.compare(u"none"_q, Qt::CaseInsensitive) == 0) {
		return std::nullopt;
	}
	if (text.startsWith(u"file://"_q, Qt::CaseInsensitive)) {
		const auto url = QUrl(text);
		if (!url.isValid() || !url.isLocalFile()) {
			return std::nullopt;
		}
		const auto local = url.toLocalFile();
		return local.isEmpty() ? std::nullopt : std::optional<QString>(local);
	}
	if (text.contains(u"://"_q)) {
		return std::nullopt;
	}
	if (text.startsWith(u"~/"_q)) {
		return QDir::homePath() + text.mid(1);
	}
	return text;
}

std::optional<QString> ParseKdePlasmaWallpaperConfig(QStringView content) {
	auto containments = std::unordered_map<QString, KdeContainmentInfo>();
	auto candidates = std::vector<KdeWallpaperCandidate>();

	auto currentGroups = std::vector<QString>();
	auto pos = qsizetype(0);
	while (pos < content.size()) {
		auto end = content.indexOf(u'\n', pos);
		if (end < 0) {
			end = content.size();
		}
		auto line = content.mid(pos, end - pos).trimmed();
		pos = end + 1;

		if (line.isEmpty() || line.startsWith(u'#') || line.startsWith(u';')) {
			continue;
		}
		if (line.startsWith(u'[') && line.endsWith(u']')) {
			currentGroups = ParseBracketGroups(line);
			continue;
		}
		const auto eq = line.indexOf(u'=');
		if (eq <= 0 || currentGroups.empty()) {
			continue;
		}
		const auto key = line.left(eq).trimmed();
		const auto value = line.mid(eq + 1).trimmed();

		if (currentGroups.size() == 2
			&& currentGroups[0] == u"Containments"_q) {
			auto &info = containments[currentGroups[1]];
			if (key == u"plugin"_q) {
				info.plugin = value.toString();
			} else if (key == u"wallpaperplugin"_q) {
				info.wallpaperPlugin = value.toString();
			} else if (key == u"lastScreen"_q) {
				auto ok = false;
				const auto screen = value.toInt(&ok);
				if (ok) {
					info.lastScreen = screen;
				}
			} else if (key == u"formfactor"_q) {
				auto ok = false;
				const auto factor = value.toInt(&ok);
				if (ok) {
					info.formFactor = factor;
				}
			}
		} else if (currentGroups.size() == 5
			&& currentGroups[0] == u"Containments"_q
			&& currentGroups[2] == u"Wallpaper"_q
			&& currentGroups[4] == u"General"_q
			&& key == u"Image"_q) {
			if (const auto parsed = ParseWallpaperUriOrPath(value)) {
				candidates.push_back({
					.containmentId = currentGroups[1],
					.wallpaperPlugin = currentGroups[3],
					.imagePath = *parsed,
				});
			}
		}
	}

	if (candidates.empty()) {
		return std::nullopt;
	}
	auto bestIndex = std::size_t(0);
	auto bestScore = ScoreKdeCandidate(candidates[0], containments);
	for (auto i = std::size_t(1); i != candidates.size(); ++i) {
		const auto score = ScoreKdeCandidate(candidates[i], containments);
		if (score > bestScore) {
			bestScore = score;
			bestIndex = i;
		}
	}
	return candidates[bestIndex].imagePath;
}

std::optional<QString> ResolveWallpaperFilePath(
		const QString &pathOrDir,
		bool darkMode) {
	if (pathOrDir.isEmpty()) {
		return std::nullopt;
	}
	const auto info = QFileInfo(pathOrDir);
	if (!info.exists()) {
		return std::nullopt;
	}
	if (info.isFile()) {
		return info.isReadable()
			? std::optional<QString>(info.absoluteFilePath())
			: std::nullopt;
	}
	if (!info.isDir()) {
		return std::nullopt;
	}
	const auto baseDir = QDir(info.absoluteFilePath());
	if (darkMode) {
		if (const auto dark = PickImageFromDirectory(
				baseDir.filePath(u"contents/images_dark"_q))) {
			return dark;
		}
	}
	if (const auto regular = PickImageFromDirectory(
			baseDir.filePath(u"contents/images"_q))) {
		return regular;
	}
	if (!darkMode) {
		if (const auto dark = PickImageFromDirectory(
				baseDir.filePath(u"contents/images_dark"_q))) {
			return dark;
		}
	}
	return std::nullopt;
}

std::optional<WallpaperFileIdentity> ProbeWallpaperFile(const QString &path) {
	if (path.isEmpty()) {
		return std::nullopt;
	}
	const auto info = QFileInfo(path);
	if (!info.exists() || !info.isFile() || !info.isReadable()) {
		return std::nullopt;
	}
	const auto canonical = info.canonicalFilePath();
	return WallpaperFileIdentity{
		.path = canonical.isEmpty() ? info.absoluteFilePath() : canonical,
		.mtimeMs = info.lastModified().toMSecsSinceEpoch(),
	};
}

std::optional<Argb> ExtractWallpaperSeedFromImage(const QImage &image) {
	if (image.isNull() || image.width() <= 0 || image.height() <= 0) {
		return std::nullopt;
	}
	auto working = image;
	if (working.width() > kWallpaperQuantizeDimension
		|| working.height() > kWallpaperQuantizeDimension) {
		const auto target = working.size().scaled(
			kWallpaperQuantizeDimension,
			kWallpaperQuantizeDimension,
			Qt::KeepAspectRatio);
		working = working.scaled(
			std::max(target.width(), 1),
			std::max(target.height(), 1),
			Qt::IgnoreAspectRatio,
			Qt::SmoothTransformation);
	}
	if (working.isNull() || working.width() <= 0 || working.height() <= 0) {
		return std::nullopt;
	}
	const auto argbImage = (working.format() == QImage::Format_ARGB32)
		? working
		: working.convertToFormat(QImage::Format_ARGB32);
	if (argbImage.isNull()) {
		return std::nullopt;
	}

	auto pixels = std::vector<Argb>();
	pixels.reserve(
		std::size_t(argbImage.width()) * std::size_t(argbImage.height()));
	for (auto y = 0; y != argbImage.height(); ++y) {
		const auto *line = reinterpret_cast<const QRgb*>(
			argbImage.constScanLine(y));
		for (auto x = 0; x != argbImage.width(); ++x) {
			pixels.push_back(Argb(line[x]));
		}
	}
	return QuantizeWallpaperSeed(pixels);
}

std::optional<Argb> ExtractWallpaperSeedFromFile(const QString &path) {
	if (path.isEmpty()) {
		return std::nullopt;
	}
	auto reader = QImageReader(path);
	reader.setAutoTransform(true);
	const auto size = reader.size();
	if (size.isValid()
		&& (size.width() > kWallpaperQuantizeDimension
			|| size.height() > kWallpaperQuantizeDimension)) {
		const auto scaled = size.scaled(
			kWallpaperQuantizeDimension,
			kWallpaperQuantizeDimension,
			Qt::KeepAspectRatio);
		reader.setScaledSize(QSize(
			std::max(scaled.width(), 1),
			std::max(scaled.height(), 1)));
	}
	const auto image = reader.read();
	if (image.isNull()) {
		return std::nullopt;
	}
	return ExtractWallpaperSeedFromImage(image);
}

WallpaperSeedCache::WallpaperSeedCache(std::size_t maxEntries)
: _maxEntries(std::max<std::size_t>(maxEntries, 1)) {
}

std::optional<std::optional<Argb>> WallpaperSeedCache::find(
		const WallpaperFileIdentity &identity) const {
	for (const auto &entry : _entries) {
		if (entry.identity == identity) {
			return entry.seedArgb;
		}
	}
	return std::nullopt;
}

void WallpaperSeedCache::store(
		const WallpaperFileIdentity &identity,
		std::optional<Argb> seedArgb) {
	const auto normalized = seedArgb
		? std::optional<Argb>(NormalizeOpaqueArgb(*seedArgb))
		: std::nullopt;
	invalidatePath(identity.path);
	if (_entries.size() >= _maxEntries) {
		_entries.pop_back();
	}
	_entries.insert(_entries.begin(), Entry{
		.identity = identity,
		.seedArgb = normalized,
	});
}

void WallpaperSeedCache::invalidatePath(const QString &path) {
	_entries.erase(
		std::remove_if(
			_entries.begin(),
			_entries.end(),
			[&](const Entry &entry) {
				return entry.identity.path == path;
			}),
		_entries.end());
}

void WallpaperSeedCache::clear() {
	_entries.clear();
}

std::size_t WallpaperSeedCache::size() const {
	return _entries.size();
}

WallpaperSeedService::WallpaperSeedService(
	std::unique_ptr<DesktopWallpaperProvider> provider,
	std::unique_ptr<WallpaperAsyncScheduler> scheduler,
	ExtractorFn extractor,
	int debounceMs)
: _provider(provider
	? std::move(provider)
	: CreateNativeDesktopWallpaperProvider())
, _scheduler(scheduler
	? std::move(scheduler)
	: CreateDefaultWallpaperScheduler())
, _extractor(std::move(extractor))
, _debounceMs(std::max(debounceMs, 0)) {
}

WallpaperSeedService::~WallpaperSeedService() {
	cancelPending();
}

void WallpaperSeedService::requestRefresh(
		bool darkMode,
		WallpaperRefreshMode mode) {
	if (mode == WallpaperRefreshMode::Debounced && _scheduler) {
		cancelPending();
		_hasDebounced = true;
		const auto weak = base::make_weak(this);
		_scheduler->scheduleDebounced(_debounceMs, [weak, darkMode] {
			if (weak) {
				weak->_hasDebounced = false;
				weak->executeRefresh(darkMode, WallpaperRefreshMode::Immediate);
			}
		});
		return;
	}
	if (_scheduler) {
		_scheduler->cancelDebounced();
	}
	_hasDebounced = false;
	executeRefresh(darkMode, mode);
}

void WallpaperSeedService::recheckOnActivate(bool darkMode) {
	if (_provider) {
		_provider->checkForChanges(darkMode);
	}
	const auto identity = probeCurrent(darkMode);
	if (_inFlight && identity == _inFlightIdentity) {
		return;
	}
	if (!_inFlight && !_hasDebounced && identity == _lastResolvedIdentity) {
		return;
	}
	requestRefresh(darkMode, WallpaperRefreshMode::Immediate);
}

void WallpaperSeedService::cancelPending() {
	if (_scheduler) {
		_scheduler->cancelDebounced();
	}
	_hasDebounced = false;
	_inFlight = false;
	_inFlightIdentity = std::nullopt;
	if (const auto cancel = base::take(_activeCancel)) {
		cancel->store(true, std::memory_order_relaxed);
	}
	++_generation;
}

bool WallpaperSeedService::hasPendingWork() const {
	return _hasDebounced || _inFlight;
}

const WallpaperSeedCache &WallpaperSeedService::cache() const {
	return _cache;
}

rpl::producer<std::optional<Argb>> WallpaperSeedService::seedExtracted() const {
	return _seedExtracted.events();
}

rpl::producer<> WallpaperSeedService::providerChanges() const {
	return _provider ? _provider->changes() : rpl::never<>();
}

void WallpaperSeedService::executeRefresh(
		bool darkMode,
		WallpaperRefreshMode mode) {
	if (const auto cancel = base::take(_activeCancel)) {
		cancel->store(true, std::memory_order_relaxed);
	}
	_inFlight = false;
	_inFlightIdentity = std::nullopt;
	const auto generation = ++_generation;

	if (mode == WallpaperRefreshMode::ManualForce && _provider) {
		_provider->checkForChanges(darkMode);
	}

	const auto identity = probeCurrent(darkMode);
	if (!identity) {
		if (mode == WallpaperRefreshMode::StartupRevalidate && _scheduler) {
			_inFlight = true;
			const auto weak = base::make_weak(this);
			_scheduler->runOffMainThread(
				[] { return std::optional<Argb>(); },
				[weak, generation](std::optional<Argb>) {
					if (weak) {
						weak->finishJob(generation, std::nullopt, std::nullopt);
					}
				});
			return;
		}
		_lastResolvedIdentity = std::nullopt;
		_seedExtracted.fire(std::nullopt);
		return;
	}

	if (mode != WallpaperRefreshMode::ManualForce) {
		if (const auto cached = _cache.find(*identity)) {
			_lastResolvedIdentity = *identity;
			if (mode == WallpaperRefreshMode::StartupRevalidate && _scheduler) {
				_inFlight = true;
				_inFlightIdentity = *identity;
				const auto weak = base::make_weak(this);
				const auto result = *cached;
				const auto id = *identity;
				_scheduler->runOffMainThread(
					[result] { return result; },
					[weak, generation, id](std::optional<Argb> seed) {
						if (weak) {
							weak->finishJob(generation, id, seed);
						}
					});
				return;
			}
			_seedExtracted.fire_copy(*cached);
			return;
		}
	}

	auto cancelToken = std::make_shared<std::atomic<bool>>(false);
	_activeCancel = cancelToken;
	_inFlight = true;
	_inFlightIdentity = *identity;

	const auto path = identity->path;
	const auto id = *identity;
	const auto extractor = _extractor;
	const auto weak = base::make_weak(this);

	auto work = [cancelToken, path, extractor]() -> std::optional<Argb> {
		if (cancelToken->load(std::memory_order_relaxed)) {
			return std::nullopt;
		}
		const auto extracted = extractor
			? extractor(path)
			: ExtractWallpaperSeedFromFile(path);
		if (cancelToken->load(std::memory_order_relaxed)) {
			return std::nullopt;
		}
		return extracted;
	};
	auto done = [weak, generation, id](std::optional<Argb> seed) {
		if (weak) {
			weak->finishJob(generation, id, seed);
		}
	};

	if (_scheduler) {
		_scheduler->runOffMainThread(std::move(work), std::move(done));
	} else {
		done(work());
	}
}

void WallpaperSeedService::finishJob(
		uint64 generation,
		std::optional<WallpaperFileIdentity> identity,
		std::optional<Argb> result) {
	if (generation != _generation) {
		return;
	}
	_inFlight = false;
	_inFlightIdentity = std::nullopt;
	_activeCancel.reset();

	const auto normalized = result
		? std::optional<Argb>(NormalizeOpaqueArgb(*result))
		: std::nullopt;
	if (identity) {
		_cache.store(*identity, normalized);
		_lastResolvedIdentity = *identity;
	} else {
		_lastResolvedIdentity = std::nullopt;
	}
	_seedExtracted.fire_copy(normalized);
}

std::optional<WallpaperFileIdentity> WallpaperSeedService::probeCurrent(
		bool darkMode) const {
	if (!_provider) {
		return std::nullopt;
	}
	const auto raw = _provider->currentWallpaperPath(darkMode);
	if (!raw) {
		return std::nullopt;
	}
	const auto resolved = ResolveWallpaperFilePath(*raw, darkMode);
	if (!resolved) {
		return std::nullopt;
	}
	return ProbeWallpaperFile(*resolved);
}

} // namespace WiredGram::MaterialYou
