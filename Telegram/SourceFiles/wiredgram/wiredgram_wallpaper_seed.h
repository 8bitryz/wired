/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"
#include "base/weak_ptr.h"
#include "wiredgram/wiredgram_material_you_palette.h"

#include <QtCore/QString>
#include <QtCore/QStringView>

#include <rpl/event_stream.h>
#include <rpl/producer.h>

#include <atomic>
#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

class QImage;

namespace WiredGram::MaterialYou {

inline constexpr auto kWallpaperQuantizeDimension = 128;
inline constexpr auto kWallpaperDebounceMs = 250;
inline constexpr auto kWallpaperCacheMaxEntries = std::size_t(32);

struct WallpaperFileIdentity {
	QString path;
	int64 mtimeMs = 0;

	friend bool operator==(
		const WallpaperFileIdentity &,
		const WallpaperFileIdentity &) = default;
};

enum class WallpaperRefreshMode {
	Immediate,
	Debounced,
	StartupRevalidate,
	ManualForce,
};

[[nodiscard]] std::optional<QString> ParseWallpaperUriOrPath(QStringView raw);
[[nodiscard]] std::optional<QString> ParseKdePlasmaWallpaperConfig(
	QStringView content);
[[nodiscard]] std::optional<QString> ResolveWallpaperFilePath(
	const QString &pathOrDir,
	bool darkMode);
[[nodiscard]] std::optional<WallpaperFileIdentity> ProbeWallpaperFile(
	const QString &path);
[[nodiscard]] std::optional<Argb> ExtractWallpaperSeedFromImage(
	const QImage &image);
[[nodiscard]] std::optional<Argb> ExtractWallpaperSeedFromFile(
	const QString &path);

class DesktopWallpaperProvider {
public:
	virtual ~DesktopWallpaperProvider() = default;

	[[nodiscard]] virtual std::optional<QString> currentWallpaperPath(
		bool darkMode) const = 0;
	[[nodiscard]] virtual rpl::producer<> changes() const = 0;
	virtual void checkForChanges(bool darkMode) {
	}

};

class WallpaperAsyncScheduler {
public:
	virtual ~WallpaperAsyncScheduler() = default;

	virtual void scheduleDebounced(int delayMs, Fn<void()> task) = 0;
	virtual void cancelDebounced() = 0;
	virtual void runOffMainThread(
		Fn<std::optional<Argb>()> work,
		Fn<void(std::optional<Argb>)> onMainDone) = 0;

};

[[nodiscard]] auto CreateNativeDesktopWallpaperProvider()
-> std::unique_ptr<DesktopWallpaperProvider>;

[[nodiscard]] auto CreateDefaultWallpaperScheduler()
-> std::unique_ptr<WallpaperAsyncScheduler>;

class WallpaperSeedCache final {
public:
	explicit WallpaperSeedCache(
		std::size_t maxEntries = kWallpaperCacheMaxEntries);

	[[nodiscard]] std::optional<std::optional<Argb>> find(
		const WallpaperFileIdentity &identity) const;
	void store(
		const WallpaperFileIdentity &identity,
		std::optional<Argb> seedArgb);
	void invalidatePath(const QString &path);
	void clear();
	[[nodiscard]] std::size_t size() const;

private:
	struct Entry {
		WallpaperFileIdentity identity;
		std::optional<Argb> seedArgb;
	};

	std::size_t _maxEntries = kWallpaperCacheMaxEntries;
	std::vector<Entry> _entries;

};

class WallpaperSeedService final : public base::has_weak_ptr {
public:
	using ExtractorFn = Fn<std::optional<Argb>(const QString &)>;

	explicit WallpaperSeedService(
		std::unique_ptr<DesktopWallpaperProvider> provider = nullptr,
		std::unique_ptr<WallpaperAsyncScheduler> scheduler = nullptr,
		ExtractorFn extractor = nullptr,
		int debounceMs = kWallpaperDebounceMs);
	WallpaperSeedService(const WallpaperSeedService &) = delete;
	WallpaperSeedService &operator=(const WallpaperSeedService &) = delete;
	~WallpaperSeedService();

	void requestRefresh(bool darkMode, WallpaperRefreshMode mode);
	void recheckOnActivate(bool darkMode);
	void cancelPending();

	[[nodiscard]] bool hasPendingWork() const;
	[[nodiscard]] const WallpaperSeedCache &cache() const;
	[[nodiscard]] rpl::producer<std::optional<Argb>> seedExtracted() const;
	[[nodiscard]] rpl::producer<> providerChanges() const;

private:
	void executeRefresh(bool darkMode, WallpaperRefreshMode mode);
	void finishJob(
		uint64 generation,
		std::optional<WallpaperFileIdentity> identity,
		std::optional<Argb> result);
	[[nodiscard]] std::optional<WallpaperFileIdentity> probeCurrent(
		bool darkMode) const;

	std::unique_ptr<DesktopWallpaperProvider> _provider;
	std::unique_ptr<WallpaperAsyncScheduler> _scheduler;
	ExtractorFn _extractor;
	int _debounceMs = kWallpaperDebounceMs;
	WallpaperSeedCache _cache;
	std::optional<WallpaperFileIdentity> _lastResolvedIdentity;
	std::optional<WallpaperFileIdentity> _inFlightIdentity;
	std::shared_ptr<std::atomic<bool>> _activeCancel;
	uint64 _generation = 0;
	bool _hasDebounced = false;
	bool _inFlight = false;
	rpl::event_stream<std::optional<Argb>> _seedExtracted;

};

} // namespace WiredGram::MaterialYou
