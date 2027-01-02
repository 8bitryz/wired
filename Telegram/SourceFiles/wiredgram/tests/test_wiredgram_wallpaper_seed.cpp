/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_wallpaper_seed.h"

#include "base/algorithm.h"
#include "tests/test_named_checks.hpp"
#include "wiredgram/wiredgram_material_you_controller.h"
#include "wiredgram/wiredgram_material_you_palette.h"
#include "wiredgram/wiredgram_material_you_settings.h"
#include "wiredgram/wiredgram_os_appearance.h"

#ifdef WIREDGRAM_TEST_CRL
#include <crl/crl_on_main.h>
#endif

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QEventLoop>
#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtGui/QColor>
#include <QtGui/QImage>

#include <rpl/event_stream.h>
#include <rpl/lifetime.h>

#include <atomic>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

namespace {

using Test::NamedChecks::Check;
using Test::NamedChecks::FirstFailure;
using WiredGram::Settings;
using namespace WiredGram::MaterialYou;

[[nodiscard]] QString ExpectTrue(const char *label, bool condition) {
	return condition
		? QString()
		: QString::fromUtf8(label) + u": expected true"_q;
}

[[nodiscard]] bool WriteSolidPng(
		const QString &path,
		int width,
		int height,
		QColor color,
		std::optional<QDateTime> mtime = std::nullopt) {
	auto image = QImage(width, height, QImage::Format_ARGB32);
	image.fill(color);
	if (!image.save(path, "PNG")) {
		return false;
	}
	if (mtime) {
		auto file = QFile(path);
		if (!file.open(QIODevice::ReadWrite)) {
			return false;
		}
		if (!file.setFileTime(*mtime, QFileDevice::FileModificationTime)) {
			return false;
		}
		file.close();
	}
	return true;
}

class FakeOsAppearanceProvider final : public OsAppearanceProvider {
public:
	explicit FakeOsAppearanceProvider(OsAppearanceSnapshot initial = {});

	[[nodiscard]] OsAppearanceSnapshot current() const override;
	[[nodiscard]] rpl::producer<OsAppearanceSnapshot> changes() const override;

	void emitSnapshot(OsAppearanceSnapshot snapshot);

private:
	OsAppearanceSnapshot _current;
	rpl::event_stream<OsAppearanceSnapshot> _changes;

};

class FakeThemeHost final : public ThemeHost {
public:
	explicit FakeThemeHost(bool initialNightMode = false);

	[[nodiscard]] bool isNightMode() const override;
	void applyMaterialYouPalette(
		const GeneratedPalette &generated,
		const PaletteRequest &request) override;
	void restoreEmbeddedTheme(bool nightMode) override;

	[[nodiscard]] const std::vector<PaletteRequest> &applied() const;

private:
	bool _nightMode = false;
	std::vector<PaletteRequest> _applied;

};

class FakeDesktopWallpaperProvider final : public DesktopWallpaperProvider {
public:
	void setPath(std::optional<QString> path);
	void setLightDarkPaths(
		std::optional<QString> lightPath,
		std::optional<QString> darkPath);
	void emitChanged();

	[[nodiscard]] std::optional<QString> currentWallpaperPath(
		bool darkMode) const override;
	[[nodiscard]] rpl::producer<> changes() const override;
	void checkForChanges(bool darkMode) override;

	[[nodiscard]] int checkCalls() const;

private:
	std::optional<QString> _lightPath;
	std::optional<QString> _darkPath;
	int _checkCalls = 0;
	rpl::event_stream<> _changes;

};

struct PendingAsyncJob {
	Fn<std::optional<Argb>()> work;
	Fn<void(std::optional<Argb>)> done;
};

class ManualWallpaperScheduler final : public WallpaperAsyncScheduler {
public:
	void scheduleDebounced(int delayMs, Fn<void()> task) override;
	void cancelDebounced() override;
	void runOffMainThread(
		Fn<std::optional<Argb>()> work,
		Fn<void(std::optional<Argb>)> onMainDone) override;

	[[nodiscard]] int debounceSchedules() const;
	[[nodiscard]] int lastDebounceDelayMs() const;
	[[nodiscard]] bool hasDebounced() const;
	void fireDebounced();

	[[nodiscard]] std::size_t pendingJobCount() const;
	void runJob(std::size_t index);
	void runAllJobs();

private:
	Fn<void()> _debounced;
	int _debounceSchedules = 0;
	int _lastDebounceDelayMs = 0;
	std::vector<PendingAsyncJob> _jobs;

};

FakeOsAppearanceProvider::FakeOsAppearanceProvider(
	OsAppearanceSnapshot initial)
: _current(initial) {
}

OsAppearanceSnapshot FakeOsAppearanceProvider::current() const {
	return _current;
}

rpl::producer<OsAppearanceSnapshot> FakeOsAppearanceProvider::changes() const {
	return _changes.events();
}

void FakeOsAppearanceProvider::emitSnapshot(OsAppearanceSnapshot snapshot) {
	_current = snapshot;
	_changes.fire(std::move(snapshot));
}

FakeThemeHost::FakeThemeHost(bool initialNightMode)
: _nightMode(initialNightMode) {
}

bool FakeThemeHost::isNightMode() const {
	return _nightMode;
}

void FakeThemeHost::applyMaterialYouPalette(
		const GeneratedPalette &,
		const PaletteRequest &request) {
	_applied.push_back(request);
}

void FakeThemeHost::restoreEmbeddedTheme(bool) {
}

const std::vector<PaletteRequest> &FakeThemeHost::applied() const {
	return _applied;
}

void FakeDesktopWallpaperProvider::setPath(std::optional<QString> path) {
	_lightPath = path;
	_darkPath = std::move(path);
}

void FakeDesktopWallpaperProvider::setLightDarkPaths(
		std::optional<QString> lightPath,
		std::optional<QString> darkPath) {
	_lightPath = std::move(lightPath);
	_darkPath = std::move(darkPath);
}

void FakeDesktopWallpaperProvider::emitChanged() {
	_changes.fire({});
}

std::optional<QString> FakeDesktopWallpaperProvider::currentWallpaperPath(
		bool darkMode) const {
	return darkMode ? _darkPath : _lightPath;
}

rpl::producer<> FakeDesktopWallpaperProvider::changes() const {
	return _changes.events();
}

void FakeDesktopWallpaperProvider::checkForChanges(bool) {
	++_checkCalls;
}

int FakeDesktopWallpaperProvider::checkCalls() const {
	return _checkCalls;
}

void ManualWallpaperScheduler::scheduleDebounced(int delayMs, Fn<void()> task) {
	++_debounceSchedules;
	_lastDebounceDelayMs = delayMs;
	_debounced = std::move(task);
}

void ManualWallpaperScheduler::cancelDebounced() {
	_debounced = nullptr;
}

void ManualWallpaperScheduler::runOffMainThread(
		Fn<std::optional<Argb>()> work,
		Fn<void(std::optional<Argb>)> onMainDone) {
	_jobs.push_back({
		.work = std::move(work),
		.done = std::move(onMainDone),
	});
}

int ManualWallpaperScheduler::debounceSchedules() const {
	return _debounceSchedules;
}

int ManualWallpaperScheduler::lastDebounceDelayMs() const {
	return _lastDebounceDelayMs;
}

bool ManualWallpaperScheduler::hasDebounced() const {
	return _debounced != nullptr;
}

void ManualWallpaperScheduler::fireDebounced() {
	if (auto task = base::take(_debounced)) {
		task();
	}
}

std::size_t ManualWallpaperScheduler::pendingJobCount() const {
	return _jobs.size();
}

void ManualWallpaperScheduler::runJob(std::size_t index) {
	if (index >= _jobs.size()) {
		return;
	}
	auto job = std::move(_jobs[index]);
	_jobs.erase(_jobs.begin() + std::ptrdiff_t(index));
	const auto result = job.work ? job.work() : std::nullopt;
	if (job.done) {
		job.done(result);
	}
}

void ManualWallpaperScheduler::runAllJobs() {
	while (!_jobs.empty()) {
		runJob(0);
	}
}

[[nodiscard]] QString CheckSyntheticImageExtractionAndDownscale() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}

	const auto bluePath = tempDir.filePath(u"blue_wallpaper.png"_q);
	const auto orangePath = tempDir.filePath(u"orange_wallpaper.png"_q);
	const auto grayPath = tempDir.filePath(u"gray_wallpaper.png"_q);
	const auto corruptPath = tempDir.filePath(u"corrupt.png"_q);
	const auto missingPath = tempDir.filePath(u"missing.png"_q);

	if (!WriteSolidPng(bluePath, 512, 320, QColor(32, 118, 224))
		|| !WriteSolidPng(orangePath, 400, 400, QColor(232, 108, 42))
		|| !WriteSolidPng(grayPath, 256, 256, QColor(128, 128, 128))) {
		return u"failed to write synthetic PNGs"_q;
	}

	{
		auto corrupt = QFile(corruptPath);
		if (!corrupt.open(QIODevice::WriteOnly)) {
			return u"failed to write corrupt file"_q;
		}
		corrupt.write("not a valid image");
		corrupt.close();
	}

	const auto blueSeed1 = ExtractWallpaperSeedFromFile(bluePath);
	const auto blueSeed2 = ExtractWallpaperSeedFromFile(bluePath);
	const auto orangeSeed = ExtractWallpaperSeedFromFile(orangePath);
	const auto graySeed = ExtractWallpaperSeedFromFile(grayPath);
	const auto corruptSeed = ExtractWallpaperSeedFromFile(corruptPath);
	const auto missingSeed = ExtractWallpaperSeedFromFile(missingPath);

	auto transparent = QImage(64, 64, QImage::Format_ARGB32);
	transparent.fill(QColor(0, 0, 0, 0));
	const auto transparentSeed = ExtractWallpaperSeedFromImage(transparent);

	const auto channelR = [](Argb c) { return int((c >> 16) & 0xFFU); };
	const auto channelB = [](Argb c) { return int(c & 0xFFU); };

	return FirstFailure({
		ExpectTrue("blue image extracts a seed", blueSeed1.has_value()),
		ExpectTrue("extraction is deterministic", blueSeed1 == blueSeed2),
		ExpectTrue(
			"blue seed is opaque and blue-dominant",
			blueSeed1
				&& ((*blueSeed1 >> 24) & 0xFFU) == 0xFFU
				&& channelB(*blueSeed1) > channelR(*blueSeed1)),
		ExpectTrue(
			"orange seed is opaque and red-dominant",
			orangeSeed
				&& ((*orangeSeed >> 24) & 0xFFU) == 0xFFU
				&& channelR(*orangeSeed) > channelB(*orangeSeed)),
		ExpectTrue(
			"distinct wallpapers yield distinct seeds",
			blueSeed1 != orangeSeed),
		ExpectTrue("achromatic gray yields nullopt", !graySeed.has_value()),
		ExpectTrue("corrupt file yields nullopt", !corruptSeed.has_value()),
		ExpectTrue("missing file yields nullopt", !missingSeed.has_value()),
		ExpectTrue(
			"fully transparent image yields nullopt",
			!transparentSeed.has_value()),
	});
}

[[nodiscard]] QString CheckUriAndKdePlasmaParsing() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}

	const auto parsedQuotedUri = ParseWallpaperUriOrPath(
		u"'file:///home/user/My%20Pictures/wall%201.png'"_q);
	const auto parsedDoubleQuoted = ParseWallpaperUriOrPath(
		u"\"/usr/share/backgrounds/bg.jpg\""_q);
	const auto parsedTilde = ParseWallpaperUriOrPath(u"~/Pictures/bg.png"_q);
	const auto parsedNone = ParseWallpaperUriOrPath(u"'none'"_q);
	const auto parsedHttp = ParseWallpaperUriOrPath(
		u"https://example.com/bg.png"_q);

	const auto kdeConfig = QString::fromUtf8(R"(
[Containments][2]
formfactor=2
lastScreen=0
plugin=org.kde.panel

[Containments][7]
formfactor=0
lastScreen=1
plugin=org.kde.plasma.folder
wallpaperplugin=org.kde.image

[Containments][7][Wallpaper][org.kde.image][General]
Image=file:///tmp/secondary.png

[Containments][1]
formfactor=0
lastScreen=0
plugin=org.kde.plasma.folder
wallpaperplugin=org.kde.image

[Containments][1][Wallpaper][org.kde.image][General]
Image=file:///tmp/primary%20wall.png
)");
	const auto kdePath = ParseKdePlasmaWallpaperConfig(kdeConfig);

	const auto pkgRoot = tempDir.filePath(u"Next"_q);
	const auto imagesDir = pkgRoot + u"/contents/images"_q;
	const auto imagesDarkDir = pkgRoot + u"/contents/images_dark"_q;
	QDir().mkpath(imagesDir);
	QDir().mkpath(imagesDarkDir);
	const auto lightSmall = imagesDir + u"/1280x720.png"_q;
	const auto lightLarge = imagesDir + u"/2560x1440.png"_q;
	const auto darkLarge = imagesDarkDir + u"/3840x2160.png"_q;
	if (!WriteSolidPng(lightSmall, 32, 32, QColor(40, 140, 220))
		|| !WriteSolidPng(lightLarge, 32, 32, QColor(40, 140, 220))
		|| !WriteSolidPng(darkLarge, 32, 32, QColor(120, 60, 210))) {
		return u"failed to create KDE package images"_q;
	}

	const auto resolvedLight = ResolveWallpaperFilePath(pkgRoot, false);
	const auto resolvedDark = ResolveWallpaperFilePath(pkgRoot, true);

	return FirstFailure({
		ExpectTrue(
			"decodes quoted percent-encoded file URI",
			parsedQuotedUri
				== std::optional<QString>(
					u"/home/user/My Pictures/wall 1.png"_q)),
		ExpectTrue(
			"parses double-quoted local path",
			parsedDoubleQuoted
				== std::optional<QString>(u"/usr/share/backgrounds/bg.jpg"_q)),
		ExpectTrue(
			"expands leading tilde path",
			parsedTilde
				== std::optional<QString>(
					QDir::homePath() + u"/Pictures/bg.png"_q)),
		ExpectTrue("treats none as unset", !parsedNone.has_value()),
		ExpectTrue("rejects remote http URI", !parsedHttp.has_value()),
		ExpectTrue(
			"selects KDE primary desktop containment wallpaper",
			kdePath == std::optional<QString>(u"/tmp/primary wall.png"_q)),
		ExpectTrue(
			"resolves highest-resolution light KDE package image",
			resolvedLight == std::optional<QString>(lightLarge)),
		ExpectTrue(
			"resolves dark KDE package image in dark mode",
			resolvedDark == std::optional<QString>(darkLarge)),
	});
}

[[nodiscard]] QString CheckCacheHitsInvalidationAndManualForce() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	const auto wallPath = tempDir.filePath(u"wall.png"_q);
	const auto t1 = QDateTime::fromSecsSinceEpoch(1700000100);
	const auto t2 = QDateTime::fromSecsSinceEpoch(1700000200);
	if (!WriteSolidPng(wallPath, 200, 200, QColor(36, 128, 220), t1)) {
		return u"failed to create initial wallpaper"_q;
	}

	auto providerOwned = std::make_unique<FakeDesktopWallpaperProvider>();
	auto *provider = providerOwned.get();
	provider->setPath(wallPath);

	auto schedulerOwned = std::make_unique<ManualWallpaperScheduler>();
	auto *scheduler = schedulerOwned.get();

	auto extractionCalls = 0;
	auto service = WallpaperSeedService(
		std::move(providerOwned),
		std::move(schedulerOwned),
		[&](const QString &path) {
			++extractionCalls;
			return ExtractWallpaperSeedFromFile(path);
		},
		250);

	auto emitted = std::vector<std::optional<Argb>>();
	auto lifetime = rpl::lifetime();
	service.seedExtracted(
	) | rpl::on_next([&](std::optional<Argb> seed) {
		emitted.push_back(seed);
	}, lifetime);

	service.requestRefresh(false, WallpaperRefreshMode::Immediate);
	scheduler->runAllJobs();
	const auto firstSeed = emitted.empty() ? std::nullopt : emitted.back();
	const auto callsAfterFirst = extractionCalls;

	service.requestRefresh(false, WallpaperRefreshMode::Immediate);
	const auto pendingAfterCacheHit = scheduler->pendingJobCount();
	const auto callsAfterCacheHit = extractionCalls;

	service.recheckOnActivate(false);
	const auto callsAfterNoopActivate = extractionCalls;

	if (!WriteSolidPng(wallPath, 200, 200, QColor(224, 96, 40), t2)) {
		return u"failed to overwrite wallpaper with new mtime"_q;
	}
	service.recheckOnActivate(false);
	scheduler->runAllJobs();
	const auto secondSeed = emitted.empty() ? std::nullopt : emitted.back();
	const auto callsAfterMtimeChange = extractionCalls;

	service.requestRefresh(false, WallpaperRefreshMode::ManualForce);
	scheduler->runAllJobs();
	const auto callsAfterManualForce = extractionCalls;

	return FirstFailure({
		ExpectTrue("initial extraction produced a seed", firstSeed.has_value()),
		ExpectTrue("first run called extractor once", callsAfterFirst == 1),
		ExpectTrue(
			"cache hit spawned no async job",
			pendingAfterCacheHit == 0 && callsAfterCacheHit == 1),
		ExpectTrue(
			"activation recheck with unchanged (path, mtime) skipped work",
			callsAfterNoopActivate == 1),
		ExpectTrue(
			"mtime change invalidated cache and re-extracted",
			callsAfterMtimeChange == 2
				&& secondSeed.has_value()
				&& secondSeed != firstSeed),
		ExpectTrue(
			"manual refresh bypassed cache and re-checked provider",
			callsAfterManualForce == 3 && provider->checkCalls() >= 2),
		ExpectTrue(
			"cache holds one updated entry for path",
			service.cache().size() == 1),
	});
}

[[nodiscard]] QString CheckDebouncingAndStaleJobCancellation() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	const auto pathA = tempDir.filePath(u"a.png"_q);
	const auto pathB = tempDir.filePath(u"b.png"_q);
	const auto pathC = tempDir.filePath(u"c.png"_q);
	if (!WriteSolidPng(pathA, 160, 160, QColor(32, 128, 224))
		|| !WriteSolidPng(pathB, 160, 160, QColor(224, 88, 48))
		|| !WriteSolidPng(pathC, 160, 160, QColor(42, 180, 96))) {
		return u"failed to create test wallpapers"_q;
	}
	const auto expectedA = ExtractWallpaperSeedFromFile(pathA);
	const auto expectedB = ExtractWallpaperSeedFromFile(pathB);
	const auto expectedC = ExtractWallpaperSeedFromFile(pathC);

	auto settings = Settings();
	auto matSettings = MaterialYouSettings(settings);
	matSettings.setEnabled(true);
	matSettings.setSource(SeedSource::DesktopWallpaper);

	auto osProvider = std::make_unique<FakeOsAppearanceProvider>(
		OsAppearanceSnapshot{ .accentArgb = Argb(0xFF4C8DF6U) });
	auto appearance = AppearanceService(settings, std::move(osProvider));
	auto hostOwned = std::make_unique<FakeThemeHost>(false);
	auto *host = hostOwned.get();

	auto wallProviderOwned = std::make_unique<FakeDesktopWallpaperProvider>();
	auto *wallProvider = wallProviderOwned.get();
	wallProvider->setPath(pathA);

	auto schedulerOwned = std::make_unique<ManualWallpaperScheduler>();
	auto *scheduler = schedulerOwned.get();

	auto wallService = std::make_unique<WallpaperSeedService>(
		std::move(wallProviderOwned),
		std::move(schedulerOwned),
		nullptr,
		200);

	auto controller = MaterialYouController(
		appearance,
		std::move(hostOwned),
		std::move(wallService));
	controller.start();
	scheduler->runAllJobs();

	const auto appliesBeforeBurst = host->applied().size();
	wallProvider->setPath(pathC);
	controller.refreshFromWallpaper();
	wallProvider->setPath(pathB);
	for (auto i = 0; i != 5; ++i) {
		wallProvider->emitChanged();
	}
	const auto pendingDuringBurst = scheduler->pendingJobCount();
	scheduler->runJob(0);
	const auto cachedDuringBurst = controller.settings().cachedSeedArgb();
	const auto appliesDuringBurst = host->applied().size();
	const auto schedulesAfterBurst = scheduler->debounceSchedules();
	const auto debouncedPendingBeforeFire = scheduler->hasDebounced();
	const auto jobsBeforeDebounceFire = scheduler->pendingJobCount();
	scheduler->fireDebounced();
	const auto debouncedPendingAfterFire = scheduler->hasDebounced();
	const auto jobsAfterDebounceFire = scheduler->pendingJobCount();
	scheduler->runAllJobs();
	const auto cachedAfterDebouncedB = controller.settings().cachedSeedArgb();

	wallProvider->setPath(pathA);
	controller.refreshFromWallpaper();
	wallProvider->setPath(pathC);
	controller.refreshFromWallpaper();
	const auto twoInFlight = scheduler->pendingJobCount();

	scheduler->runJob(1);
	const auto seedAfterNewerJob = controller.activeSeed().seedArgb;
	const auto appliesAfterNewerJob = host->applied().size();

	scheduler->runJob(0);
	const auto seedAfterStaleJob = controller.activeSeed().seedArgb;
	const auto appliesAfterStaleJob = host->applied().size();

	wallProvider->setPath(pathB);
	controller.refreshFromWallpaper();
	const auto jobsBeforeSourceSwitch = scheduler->pendingJobCount();
	controller.setSource(SeedSource::CustomColor);
	scheduler->runAllJobs();
	const auto seedAfterSourceSwitch = controller.activeSeed();

	return FirstFailure({
		ExpectTrue("expected seeds computed", expectedA && expectedB && expectedC),
		ExpectTrue(
			"superseded wallpaper cannot repaint or update cache during debounce",
			pendingDuringBurst == 1
				&& cachedDuringBurst == expectedA
				&& appliesDuringBurst == appliesBeforeBurst),
		ExpectTrue(
			"5 change bursts coalesced into one debounced job",
			schedulesAfterBurst == 5
				&& scheduler->lastDebounceDelayMs() == 200
				&& debouncedPendingBeforeFire
				&& !debouncedPendingAfterFire
				&& jobsBeforeDebounceFire == 0
				&& jobsAfterDebounceFire == 1),
		ExpectTrue(
			"debounced refresh applied wallpaper B seed",
			cachedAfterDebouncedB == expectedB),
		ExpectTrue("two concurrent jobs queued for stale test", twoInFlight == 2),
		ExpectTrue(
			"late completion of superseded job is ignored",
			seedAfterNewerJob == *expectedC
				&& seedAfterStaleJob == seedAfterNewerJob
				&& appliesAfterStaleJob == appliesAfterNewerJob),
		ExpectTrue(
			"switching away from DesktopWallpaper cancels in-flight job",
			jobsBeforeSourceSwitch == 1
				&& seedAfterSourceSwitch.resolvedFrom
					== ResolvedSeedOrigin::CustomColor
				&& seedAfterSourceSwitch.seedArgb == kDefaultSeedArgb),
	});
}

[[nodiscard]] QString CheckOffMainThreadWorkerExecution() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	const auto wallPath = tempDir.filePath(u"threaded.png"_q);
	if (!WriteSolidPng(wallPath, 256, 256, QColor(44, 150, 210))) {
		return u"failed to write threaded wallpaper"_q;
	}

	auto providerOwned = std::make_unique<FakeDesktopWallpaperProvider>();
	providerOwned->setPath(wallPath);

	const auto mainThreadId = std::this_thread::get_id();
	auto ranOffMainThread = std::make_shared<std::atomic<bool>>(false);

	auto service = WallpaperSeedService(
		std::move(providerOwned),
		CreateDefaultWallpaperScheduler(),
		[mainThreadId, ranOffMainThread](const QString &path) {
			if (std::this_thread::get_id() != mainThreadId) {
				ranOffMainThread->store(true, std::memory_order_release);
			}
			return ExtractWallpaperSeedFromFile(path);
		});

	auto loop = QEventLoop();
	auto receivedSeed = std::optional<Argb>();
	auto receivedOnMain = false;
	auto lifetime = rpl::lifetime();
	service.seedExtracted(
	) | rpl::on_next([&](std::optional<Argb> seed) {
		receivedSeed = seed;
		receivedOnMain = (std::this_thread::get_id() == mainThreadId);
		loop.quit();
	}, lifetime);

	service.requestRefresh(false, WallpaperRefreshMode::Immediate);
	if (!receivedOnMain) {
		QTimer::singleShot(10000, &loop, &QEventLoop::quit);
		loop.exec();
	}

	return FirstFailure({
		ExpectTrue(
			"quantization ran on a non-UI worker thread",
			ranOffMainThread->load(std::memory_order_acquire)),
		ExpectTrue(
			"result delivered back on the main thread",
			receivedOnMain && receivedSeed.has_value()),
	});
}

[[nodiscard]] QString CheckFallbackLadderAndStatusLabels() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	const auto colorfulPath = tempDir.filePath(u"colorful.png"_q);
	const auto grayPath = tempDir.filePath(u"gray.png"_q);
	const auto corruptPath = tempDir.filePath(u"corrupt.png"_q);
	const auto missingPath = tempDir.filePath(u"missing.png"_q);

	if (!WriteSolidPng(colorfulPath, 192, 192, QColor(48, 176, 132))
		|| !WriteSolidPng(grayPath, 192, 192, QColor(120, 120, 120))) {
		return u"failed to create fallback images"_q;
	}
	{
		auto corrupt = QFile(corruptPath);
		if (!corrupt.open(QIODevice::WriteOnly)) {
			return u"failed to write corrupt file"_q;
		}
		corrupt.write("corrupt");
		corrupt.close();
	}

	auto settings = Settings();
	auto matSettings = MaterialYouSettings(settings);
	matSettings.setEnabled(true);
	matSettings.setSource(SeedSource::DesktopWallpaper);

	auto osProviderOwned = std::make_unique<FakeOsAppearanceProvider>(
		OsAppearanceSnapshot{ .accentArgb = Argb(0xFF4C8DF6U) });
	auto *osProvider = osProviderOwned.get();
	auto appearance = AppearanceService(settings, std::move(osProviderOwned));
	auto hostOwned = std::make_unique<FakeThemeHost>(false);

	auto wallProviderOwned = std::make_unique<FakeDesktopWallpaperProvider>();
	auto *wallProvider = wallProviderOwned.get();
	wallProvider->setPath(colorfulPath);

	auto schedulerOwned = std::make_unique<ManualWallpaperScheduler>();
	auto *scheduler = schedulerOwned.get();

	auto controller = MaterialYouController(
		appearance,
		std::move(hostOwned),
		std::make_unique<WallpaperSeedService>(
			std::move(wallProviderOwned),
			std::move(schedulerOwned)));
	controller.setQtHighlightArgb(0xFF7B6CE6U);
	controller.start();
	scheduler->runAllJobs();
	const auto colorfulResolved = controller.activeSeed();

	wallProvider->setPath(missingPath);
	controller.refreshFromWallpaper();
	scheduler->runAllJobs();
	const auto missingFallback = controller.activeSeed();

	osProvider->emitSnapshot({ .accentArgb = std::nullopt });
	wallProvider->setPath(corruptPath);
	controller.refreshFromWallpaper();
	scheduler->runAllJobs();
	const auto corruptFallback = controller.activeSeed();

	controller.setQtHighlightArgb(std::nullopt);
	wallProvider->setPath(grayPath);
	controller.refreshFromWallpaper();
	scheduler->runAllJobs();
	const auto achromaticFallback = controller.activeSeed();

	return FirstFailure({
		ExpectTrue(
			"colorful wallpaper resolves directly as Desktop wallpaper",
			!colorfulResolved.isFallback
				&& colorfulResolved.resolvedFrom
					== ResolvedSeedOrigin::DesktopWallpaper
				&& colorfulResolved.statusLabel == u"Desktop wallpaper"_q),
		ExpectTrue(
			"missing wallpaper falls back to OS accent with accurate status",
			missingFallback.isFallback
				&& missingFallback.seedArgb == 0xFF4C8DF6U
				&& missingFallback.resolvedFrom == ResolvedSeedOrigin::OsAccent
				&& missingFallback.statusLabel == u"Fallback: System accent"_q),
		ExpectTrue(
			"unreadable wallpaper without OS accent falls back to Qt highlight",
			corruptFallback.isFallback
				&& corruptFallback.seedArgb == 0xFF7B6CE6U
				&& corruptFallback.resolvedFrom
					== ResolvedSeedOrigin::QtHighlight
				&& corruptFallback.statusLabel == u"Fallback: Qt highlight"_q),
		ExpectTrue(
			"achromatic wallpaper without OS/Qt accent falls back to #66C28B",
			achromaticFallback.isFallback
				&& achromaticFallback.seedArgb == kDefaultSeedArgb
				&& achromaticFallback.resolvedFrom
					== ResolvedSeedOrigin::DefaultGreen
				&& achromaticFallback.statusLabel
					== u"Fallback: WiredGram green"_q),
	});
}

[[nodiscard]] QString CheckStartupCachedSeedAndNoopRepaintSkipping() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	const auto lightPath = tempDir.filePath(u"light.png"_q);
	const auto darkPath = tempDir.filePath(u"dark.png"_q);
	if (!WriteSolidPng(lightPath, 200, 200, QColor(42, 148, 226))
		|| !WriteSolidPng(darkPath, 200, 200, QColor(214, 78, 126))) {
		return u"failed to write startup test wallpapers"_q;
	}
	const auto lightSeed = ExtractWallpaperSeedFromFile(lightPath);
	const auto darkSeed = ExtractWallpaperSeedFromFile(darkPath);
	if (!lightSeed || !darkSeed || *lightSeed == *darkSeed) {
		return u"failed to extract distinct startup test seeds"_q;
	}

	auto settingsMatch = Settings();
	auto matMatch = MaterialYouSettings(settingsMatch);
	matMatch.setEnabled(true);
	matMatch.setSource(SeedSource::DesktopWallpaper);
	matMatch.setCachedSeedArgb(*lightSeed);

	auto osMatch = std::make_unique<FakeOsAppearanceProvider>(
		OsAppearanceSnapshot{ .accentArgb = Argb(0xFF4C8DF6U) });
	auto appearanceMatch = AppearanceService(settingsMatch, std::move(osMatch));
	auto hostMatchOwned = std::make_unique<FakeThemeHost>(false);
	auto *hostMatch = hostMatchOwned.get();
	auto wallMatchOwned = std::make_unique<FakeDesktopWallpaperProvider>();
	auto *wallMatch = wallMatchOwned.get();
	wallMatch->setLightDarkPaths(lightPath, darkPath);
	auto schedMatchOwned = std::make_unique<ManualWallpaperScheduler>();
	auto *schedMatch = schedMatchOwned.get();

	auto matchController = MaterialYouController(
		appearanceMatch,
		std::move(hostMatchOwned),
		std::make_unique<WallpaperSeedService>(
			std::move(wallMatchOwned),
			std::move(schedMatchOwned)));

	matchController.start();
	const auto matchSyncApplies = hostMatch->applied().size();
	const auto matchUsingCacheBeforeAsync =
		matchController.usingStartupCachedSeed();
	const auto matchPendingJobs = schedMatch->pendingJobCount();

	schedMatch->runAllJobs();
	const auto matchAppliesAfterRevalidate = hostMatch->applied().size();
	const auto matchUsingCacheAfterAsync =
		matchController.usingStartupCachedSeed();

	matchController.setDarkMode(true);
	schedMatch->runAllJobs();
	const auto darkModeSeed = matchController.activeSeed().seedArgb;

	auto settingsDiff = Settings();
	auto matDiff = MaterialYouSettings(settingsDiff);
	matDiff.setEnabled(true);
	matDiff.setSource(SeedSource::DesktopWallpaper);
	matDiff.setCachedSeedArgb(*lightSeed);

	auto osDiff = std::make_unique<FakeOsAppearanceProvider>(
		OsAppearanceSnapshot{ .accentArgb = Argb(0xFF4C8DF6U) });
	auto appearanceDiff = AppearanceService(settingsDiff, std::move(osDiff));
	auto hostDiffOwned = std::make_unique<FakeThemeHost>(false);
	auto *hostDiff = hostDiffOwned.get();
	auto wallDiffOwned = std::make_unique<FakeDesktopWallpaperProvider>();
	wallDiffOwned->setPath(darkPath);
	auto schedDiffOwned = std::make_unique<ManualWallpaperScheduler>();
	auto *schedDiff = schedDiffOwned.get();

	auto diffController = MaterialYouController(
		appearanceDiff,
		std::move(hostDiffOwned),
		std::make_unique<WallpaperSeedService>(
			std::move(wallDiffOwned),
			std::move(schedDiffOwned)));

	diffController.start();
	const auto diffSyncApplies = hostDiff->applied().size();
	schedDiff->runAllJobs();
	const auto diffAppliesAfterRevalidate = hostDiff->applied().size();
	const auto diffFinalSeed = hostDiff->applied().back().seed;
	const auto diffPersistedCache = matDiff.cachedSeedArgb();

	return FirstFailure({
		ExpectTrue(
			"startup paints synchronously from cachedSeed before async completes",
			matchSyncApplies == 1
				&& matchUsingCacheBeforeAsync
				&& matchPendingJobs == 1
				&& hostMatch->applied()[0].seed == *lightSeed),
		ExpectTrue(
			"matching background quantization skips redundant repaint",
			matchAppliesAfterRevalidate == 1 && !matchUsingCacheAfterAsync),
		ExpectTrue(
			"switching dark mode extracts dark-mode wallpaper seed",
			darkModeSeed == *darkSeed),
		ExpectTrue(
			"different background quantization repaints once and updates cachedSeed",
			diffSyncApplies == 1
				&& diffAppliesAfterRevalidate == 2
				&& diffFinalSeed == *darkSeed
				&& diffPersistedCache == darkSeed),
	});
}

} // namespace

int main(int argc, char *argv[]) {
	auto app = QCoreApplication(argc, argv);
#ifdef WIREDGRAM_TEST_CRL
	crl::init_main_queue([](void (*call)(void*), void *argument) {
		QTimer::singleShot(0, QCoreApplication::instance(), [=] {
			call(argument);
		});
	});
#endif
	return Test::NamedChecks::Run({
		{
			"wallpaper-seed.synthetic-image-extraction-and-downscale",
			CheckSyntheticImageExtractionAndDownscale,
		},
		{
			"wallpaper-seed.uri-and-kde-plasma-config-parsing",
			CheckUriAndKdePlasmaParsing,
		},
		{
			"wallpaper-seed.cache-hits-invalidation-and-manual-force",
			CheckCacheHitsInvalidationAndManualForce,
		},
		{
			"wallpaper-seed.debouncing-and-stale-job-cancellation",
			CheckDebouncingAndStaleJobCancellation,
		},
		{
			"wallpaper-seed.off-main-thread-real-worker-execution",
			CheckOffMainThreadWorkerExecution,
		},
		{
			"wallpaper-seed.fallback-chain-and-status-labels",
			CheckFallbackLadderAndStatusLabels,
		},
		{
			"wallpaper-seed.startup-cached-seed-and-noop-repaint-skip",
			CheckStartupCachedSeedAndNoopRepaintSkipping,
		},
	});
}
