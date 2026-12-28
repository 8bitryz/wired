/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_account_safety.h"

#include "base/basic_types.h"
#include "tests/test_named_checks.hpp"
#include "wiredgram/wiredgram_files.h"

#include <QtCore/QByteArray>
#include <QtCore/QDataStream>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QIODevice>
#include <QtCore/QTemporaryDir>

#include <limits>
#include <numeric>
#include <vector>

namespace {

using Test::NamedChecks::Check;
using Test::NamedChecks::FirstFailure;

[[nodiscard]] QString ExpectTrue(const char *label, bool condition) {
	return condition
		? QString()
		: QString::fromUtf8(label) + u": expected true"_q;
}

[[nodiscard]] QString MakeHexAccountName(int index, bool uppercase) {
	const auto hex = QString::number(
		quint64(0x1000000000000000ULL) + quint64(index),
		16).rightJustified(16, u'0');
	return uppercase ? hex.toUpper() : hex.toLower();
}

[[nodiscard]] QString CreateAccountFixture(
		const QString &dataDir,
		const QString &accountName,
		bool withTgw) {
	const auto accountDir = dataDir + u'/' + accountName;
	auto error = QString();
	if (!WiredGram::WriteFileAtomic(
			accountDir + u"/map0"_q,
			"account-map"_q,
			&error)) {
		return u"failed to write account map: "_q + error;
	}
	if (withTgw) {
		if (!WiredGram::WriteFileAtomic(
				accountDir + u"/tgw/index0"_q,
				"widget-index"_q,
				&error)) {
			return u"failed to write tgw index: "_q + error;
		}
		if (!WiredGram::WriteFileAtomic(
				accountDir + u"/tgw/nested/record0"_q,
				"widget-record"_q,
				&error)) {
			return u"failed to write tgw nested record: "_q + error;
		}
	}
	return QString();
}

[[nodiscard]] QString CheckEraseAccountCounts() {
	for (const auto count : { 0, 1, 7, 105 }) {
		auto tempDir = QTemporaryDir();
		if (!tempDir.isValid()) {
			return u"failed to create temporary directory"_q;
		}
		const auto dataDir = tempDir.filePath(u"tdata"_q);
		if (!QDir().mkpath(dataDir)) {
			return u"failed to create tdata directory"_q;
		}
		auto accountNames = std::vector<QString>();
		accountNames.reserve(count);
		for (auto i = 0; i != count; ++i) {
			const auto name = MakeHexAccountName(i, (i % 2) == 0);
			const auto err = CreateAccountFixture(dataDir, name, true);
			if (!err.isEmpty()) {
				return err;
			}
			accountNames.push_back(name);
		}
		const auto discovered = WiredGram::DiscoverAccountWidgetStorageFolders(
			dataDir);
		if (int(discovered.size()) != count) {
			return u"discovered count mismatch for %1: got %2"_q
				.arg(count)
				.arg(discovered.size());
		}
		if (!WiredGram::EraseAccountWidgetStorageFolders(dataDir)) {
			return u"EraseAccountWidgetStorageFolders failed for count %1"_q
				.arg(count);
		}
		for (const auto &name : accountNames) {
			if (QFileInfo::exists(dataDir + u'/' + name + u"/tgw"_q)) {
				return u"tgw folder remained for "_q + name;
			}
			if (!QFileInfo::exists(dataDir + u'/' + name + u"/map0"_q)) {
				return u"account sibling file deleted for "_q + name;
			}
		}
	}
	return QString();
}

[[nodiscard]] QString CheckEraseOrphanedAccountFolders() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto dataDir = tempDir.filePath(u"tdata"_q);
	const auto orphanA = u"D877F783D5D3EF8C"_q;
	const auto orphanB = u"0123456789abcdef"_q;
	const auto noTgw = u"FEDCBA9876543210"_q;
	auto error = QString();
	if (!WiredGram::WriteFileAtomic(
			dataDir + u'/' + orphanA + u"/tgw/indexs"_q,
			"orphan-a"_q,
			&error)
		|| !WiredGram::WriteFileAtomic(
			dataDir + u'/' + orphanB + u"/tgw/rec0"_q,
			"orphan-b"_q,
			&error)) {
		return u"failed to create orphan fixtures: "_q + error;
	}
	const auto err = CreateAccountFixture(dataDir, noTgw, false);
	if (!err.isEmpty()) {
		return err;
	}

	const auto ok = WiredGram::EraseAccountWidgetStorageFolders(dataDir);
	return FirstFailure({
		ExpectTrue("orphan erase succeeded", ok),
		ExpectTrue(
			"uppercase orphan tgw removed",
			!QFileInfo::exists(dataDir + u'/' + orphanA + u"/tgw"_q)),
		ExpectTrue(
			"lowercase orphan tgw removed",
			!QFileInfo::exists(dataDir + u'/' + orphanB + u"/tgw"_q)),
		ExpectTrue(
			"account without tgw preserved",
			QFileInfo::exists(dataDir + u'/' + noTgw + u"/map0"_q)),
	});
}

[[nodiscard]] QString CheckUnrelatedSiblingsPreserved() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto dataDir = tempDir.filePath(u"tdata"_q);
	const auto keepFiles = std::vector<QString>{
		dataDir + u"/key_datas"_q,
		dataDir + u"/settings.json"_q,
		dataDir + u"/0123456789abcdef"_q,
		dataDir + u"/tgw/resources.js"_q,
		dataDir + u"/dumps/tgw/keep.txt"_q,
		dataDir + u"/user_data/tgw/keep.txt"_q,
		dataDir + u"/temp_data/tgw/keep.txt"_q,
		dataDir + u"/0123456789abcde/tgw/keep.txt"_q,
		dataDir + u"/0123456789abcdef0/tgw/keep.txt"_q,
		dataDir + u"/0123456789abcdeg/tgw/keep.txt"_q,
		dataDir + u"/1111111111111111/tgw"_q,
	};
	auto error = QString();
	for (const auto &path : keepFiles) {
		if (!WiredGram::WriteFileAtomic(path, "keep"_q, &error)) {
			return u"failed to write sibling fixture: "_q + error;
		}
	}
	const auto targetAccount = u"aabbccdd00112233"_q;
	const auto err = CreateAccountFixture(dataDir, targetAccount, true);
	if (!err.isEmpty()) {
		return err;
	}

	const auto discovered = WiredGram::DiscoverAccountWidgetStorageFolders(
		dataDir);
	const auto erased = WiredGram::EraseAccountWidgetStorageFolders(dataDir);
	if (!erased) {
		return u"EraseAccountWidgetStorageFolders failed"_q;
	}
	if (discovered.size() != 1) {
		return u"expected exactly 1 discovered folder, got %1"_q
			.arg(discovered.size());
	}
	if (QFileInfo::exists(dataDir + u'/' + targetAccount + u"/tgw"_q)) {
		return u"target account tgw was not removed"_q;
	}
	if (!QFileInfo::exists(dataDir + u'/' + targetAccount + u"/map0"_q)) {
		return u"target account map0 was removed"_q;
	}
	for (const auto &path : keepFiles) {
		if (!QFileInfo::exists(path)) {
			return u"unrelated sibling was deleted: "_q + path;
		}
	}
	return QString();
}

[[nodiscard]] QString CheckSymlinksNotTraversedDestructively() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto dataDir = tempDir.filePath(u"tdata"_q);
	const auto outsideDir = tempDir.filePath(u"outside"_q);
	auto error = QString();
	if (!WiredGram::WriteFileAtomic(
			outsideDir + u"/secret.txt"_q,
			"top-secret"_q,
			&error)
		|| !WiredGram::WriteFileAtomic(
			outsideDir + u"/tgw/secret.txt"_q,
			"nested-secret"_q,
			&error)) {
		return u"failed to create outside fixture: "_q + error;
	}
	const auto accountSymlink = dataDir + u"/aaaaaaaaaaaaaaaa"_q;
	const auto tgwSymlinkParent = dataDir + u"/bbbbbbbbbbbbbbbb"_q;
	const auto tgwSymlink = tgwSymlinkParent + u"/tgw"_q;
	const auto realAccount = u"cccccccccccccccc"_q;
	const auto brokenSymlink = dataDir + u"/dddddddddddddddd"_q;
	if (!QDir().mkpath(tgwSymlinkParent)) {
		return u"failed to create tgwSymlinkParent"_q;
	}
	const auto err = CreateAccountFixture(dataDir, realAccount, true);
	if (!err.isEmpty()) {
		return err;
	}
	const auto innerEscapeLink = dataDir
		+ u'/'
		+ realAccount
		+ u"/tgw/escape"_q;
	if (!QFile::link(outsideDir, accountSymlink)
		|| !QFile::link(outsideDir, tgwSymlink)
		|| !QFile::link(outsideDir, innerEscapeLink)
		|| !QFile::link(
			tempDir.filePath(u"missing_target"_q),
			brokenSymlink)) {
		return u"failed to create symlink fixtures"_q;
	}

	const auto discovered = WiredGram::DiscoverAccountWidgetStorageFolders(
		dataDir);
	const auto erased = WiredGram::EraseAccountWidgetStorageFolders(dataDir);
	return FirstFailure({
		ExpectTrue("symlink test erase succeeded", erased),
		ExpectTrue("only real account tgw discovered", discovered.size() == 1),
		ExpectTrue(
			"outside secret preserved",
			QFileInfo::exists(outsideDir + u"/secret.txt"_q)),
		ExpectTrue(
			"outside tgw secret preserved",
			QFileInfo::exists(outsideDir + u"/tgw/secret.txt"_q)),
		ExpectTrue(
			"account symlink left untouched",
			QFileInfo(accountSymlink).isSymLink()),
		ExpectTrue(
			"tgw symlink left untouched",
			QFileInfo(tgwSymlink).isSymLink()),
		ExpectTrue(
			"broken symlink left untouched",
			QFileInfo(brokenSymlink).isSymLink()),
		ExpectTrue(
			"real account tgw removed",
			!QFileInfo::exists(dataDir + u'/' + realAccount + u"/tgw"_q)),
	});
}

[[nodiscard]] QString CheckMissingEmptyAndFileDataDirs() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto missingDir = tempDir.filePath(u"missing/tdata"_q);
	const auto emptyDir = tempDir.filePath(u"empty_tdata"_q);
	const auto filePath = tempDir.filePath(u"not_a_dir"_q);
	if (!QDir().mkpath(emptyDir)) {
		return u"failed to create empty dir"_q;
	}
	auto error = QString();
	if (!WiredGram::WriteFileAtomic(filePath, "regular-file"_q, &error)) {
		return u"failed to create file fixture: "_q + error;
	}

	return FirstFailure({
		ExpectTrue(
			"empty path discovers nothing",
			WiredGram::DiscoverAccountWidgetStorageFolders(QString()).empty()),
		ExpectTrue(
			"empty path erase is no-op",
			WiredGram::EraseAccountWidgetStorageFolders(QString())),
		ExpectTrue(
			"missing dir discovers nothing",
			WiredGram::DiscoverAccountWidgetStorageFolders(missingDir).empty()),
		ExpectTrue(
			"missing dir erase is no-op",
			WiredGram::EraseAccountWidgetStorageFolders(missingDir)),
		ExpectTrue(
			"missing dir stays absent",
			!QFileInfo::exists(missingDir)),
		ExpectTrue(
			"empty dir discovers nothing",
			WiredGram::DiscoverAccountWidgetStorageFolders(emptyDir).empty()),
		ExpectTrue(
			"empty dir erase is no-op",
			WiredGram::EraseAccountWidgetStorageFolders(emptyDir)),
		ExpectTrue(
			"file path discovers nothing",
			WiredGram::DiscoverAccountWidgetStorageFolders(filePath).empty()),
		ExpectTrue(
			"file path erase is no-op",
			WiredGram::EraseAccountWidgetStorageFolders(filePath)),
		ExpectTrue(
			"file path preserved",
			QFileInfo::exists(filePath)),
	});
}

[[nodiscard]] QString CheckReorderIntervalContainsBounds() {
	constexpr auto kMin = std::numeric_limits<int>::min();
	constexpr auto kMax = std::numeric_limits<int>::max();

	const auto normal = WiredGram::ReorderInterval{ .from = 3, .length = 2 };
	const auto zeroLen = WiredGram::ReorderInterval{ .from = 3, .length = 0 };
	const auto negLen = WiredGram::ReorderInterval{ .from = 3, .length = -5 };
	const auto minLen = WiredGram::ReorderInterval{ .from = 0, .length = kMin };
	const auto atMaxOne = WiredGram::ReorderInterval{
		.from = kMax,
		.length = 1,
	};
	const auto nearMaxOver = WiredGram::ReorderInterval{
		.from = kMax - 2,
		.length = 5,
	};
	const auto nearMaxExact = WiredGram::ReorderInterval{
		.from = kMax - 2,
		.length = 2,
	};
	const auto maxBoth = WiredGram::ReorderInterval{
		.from = kMax,
		.length = kMax,
	};
	const auto fromOneMaxLen = WiredGram::ReorderInterval{
		.from = 1,
		.length = kMax,
	};
	const auto fromZeroMaxLen = WiredGram::ReorderInterval{
		.from = 0,
		.length = kMax,
	};
	const auto fromMinOne = WiredGram::ReorderInterval{
		.from = kMin,
		.length = 1,
	};
	const auto fromMinMaxLen = WiredGram::ReorderInterval{
		.from = kMin,
		.length = kMax,
	};

	return FirstFailure({
		ExpectTrue("normal before start", !normal.contains(2)),
		ExpectTrue("normal at start", normal.contains(3)),
		ExpectTrue("normal at last", normal.contains(4)),
		ExpectTrue("normal at end", !normal.contains(5)),
		ExpectTrue("zero length rejects start", !zeroLen.contains(3)),
		ExpectTrue("negative length rejects start", !negLen.contains(3)),
		ExpectTrue("negative length rejects inside", !negLen.contains(0)),
		ExpectTrue("INT_MIN length rejects", !minLen.contains(0)),
		ExpectTrue("INT_MAX len 1 rejects below", !atMaxOne.contains(kMax - 1)),
		ExpectTrue("INT_MAX len 1 contains INT_MAX", atMaxOne.contains(kMax)),
		ExpectTrue("INT_MAX len 1 rejects zero", !atMaxOne.contains(0)),
		ExpectTrue(
			"near INT_MAX overflow rejects below",
			!nearMaxOver.contains(kMax - 3)),
		ExpectTrue(
			"near INT_MAX overflow contains start",
			nearMaxOver.contains(kMax - 2)),
		ExpectTrue(
			"near INT_MAX overflow contains INT_MAX",
			nearMaxOver.contains(kMax)),
		ExpectTrue(
			"near INT_MAX exact contains start",
			nearMaxExact.contains(kMax - 2)),
		ExpectTrue(
			"near INT_MAX exact contains last",
			nearMaxExact.contains(kMax - 1)),
		ExpectTrue(
			"near INT_MAX exact rejects INT_MAX",
			!nearMaxExact.contains(kMax)),
		ExpectTrue("INT_MAX/INT_MAX rejects below", !maxBoth.contains(kMax - 1)),
		ExpectTrue("INT_MAX/INT_MAX contains INT_MAX", maxBoth.contains(kMax)),
		ExpectTrue("from 1 len INT_MAX rejects 0", !fromOneMaxLen.contains(0)),
		ExpectTrue("from 1 len INT_MAX contains 1", fromOneMaxLen.contains(1)),
		ExpectTrue(
			"from 1 len INT_MAX contains INT_MAX",
			fromOneMaxLen.contains(kMax)),
		ExpectTrue(
			"from 0 len INT_MAX rejects -1",
			!fromZeroMaxLen.contains(-1)),
		ExpectTrue("from 0 len INT_MAX contains 0", fromZeroMaxLen.contains(0)),
		ExpectTrue(
			"from 0 len INT_MAX contains INT_MAX-1",
			fromZeroMaxLen.contains(kMax - 1)),
		ExpectTrue(
			"from 0 len INT_MAX rejects INT_MAX",
			!fromZeroMaxLen.contains(kMax)),
		ExpectTrue("from INT_MIN len 1 contains INT_MIN", fromMinOne.contains(kMin)),
		ExpectTrue(
			"from INT_MIN len 1 rejects INT_MIN+1",
			!fromMinOne.contains(kMin + 1)),
		ExpectTrue(
			"from INT_MIN len INT_MAX contains INT_MIN",
			fromMinMaxLen.contains(kMin)),
		ExpectTrue(
			"from INT_MIN len INT_MAX contains -2",
			fromMinMaxLen.contains(-2)),
		ExpectTrue(
			"from INT_MIN len INT_MAX rejects -1",
			!fromMinMaxLen.contains(-1)),
	});
}

[[nodiscard]] QString CheckPinnedIntervalGuardBoundaries() {
	constexpr auto kMin = std::numeric_limits<int>::min();
	constexpr auto kMax = std::numeric_limits<int>::max();

	const auto lockedSingle = WiredGram::ComputeLockedAccountPinnedInterval(3, 4);
	const auto lockedTail = WiredGram::ComputeLockedAccountPinnedInterval(3, 6);
	const auto lockedAllZero = WiredGram::ComputeLockedAccountPinnedInterval(0, 5);
	const auto lockedNegLimit = WiredGram::ComputeLockedAccountPinnedInterval(-4, 5);
	const auto lockedExtreme = WiredGram::ComputeLockedAccountPinnedInterval(
		kMin,
		kMax);
	const auto lockedNearMax = WiredGram::ComputeLockedAccountPinnedInterval(
		kMax - 1,
		kMax);

	return FirstFailure({
		ExpectTrue(
			"zero rows has no pinned interval",
			!WiredGram::ComputeLockedAccountPinnedInterval(3, 0).has_value()),
		ExpectTrue(
			"negative rows has no pinned interval",
			!WiredGram::ComputeLockedAccountPinnedInterval(3, -2).has_value()),
		ExpectTrue(
			"below limit has no pinned interval",
			!WiredGram::ComputeLockedAccountPinnedInterval(3, 2).has_value()),
		ExpectTrue(
			"at limit has no pinned interval",
			!WiredGram::ComputeLockedAccountPinnedInterval(3, 3).has_value()),
		ExpectTrue(
			"below 100 ceiling has no pinned interval",
			!WiredGram::ComputeLockedAccountPinnedInterval(100, 7).has_value()),
		ExpectTrue(
			"at 100 ceiling has no pinned interval",
			!WiredGram::ComputeLockedAccountPinnedInterval(100, 100).has_value()),
		ExpectTrue(
			"INT_MAX limit with small count has no pinned interval",
			!WiredGram::ComputeLockedAccountPinnedInterval(kMax, 10).has_value()),
		ExpectTrue(
			"INT_MAX limit at INT_MAX count has no pinned interval",
			!WiredGram::ComputeLockedAccountPinnedInterval(kMax, kMax).has_value()),
		ExpectTrue(
			"single locked row interval matches",
			lockedSingle.has_value()
				&& (*lockedSingle == WiredGram::ReorderInterval{ 3, 1 })),
		ExpectTrue(
			"single locked row contains index 3",
			lockedSingle.has_value() && lockedSingle->contains(3)),
		ExpectTrue(
			"single locked row rejects unlocked index 2",
			lockedSingle.has_value() && !lockedSingle->contains(2)),
		ExpectTrue(
			"single locked row rejects index 4",
			lockedSingle.has_value() && !lockedSingle->contains(4)),
		ExpectTrue(
			"locked tail interval matches",
			lockedTail.has_value()
				&& (*lockedTail == WiredGram::ReorderInterval{ 3, 3 })),
		ExpectTrue(
			"zero limit locks all rows",
			lockedAllZero.has_value()
				&& (*lockedAllZero == WiredGram::ReorderInterval{ 0, 5 })),
		ExpectTrue(
			"negative limit clamps to zero",
			lockedNegLimit.has_value()
				&& (*lockedNegLimit == WiredGram::ReorderInterval{ 0, 5 })),
		ExpectTrue(
			"INT_MIN limit with INT_MAX rows avoids overflow",
			lockedExtreme.has_value()
				&& (*lockedExtreme == WiredGram::ReorderInterval{ 0, kMax })),
		ExpectTrue(
			"near INT_MAX locked row matches",
			lockedNearMax.has_value()
				&& (*lockedNearMax == WiredGram::ReorderInterval{ kMax - 1, 1 })),
		ExpectTrue(
			"near INT_MAX locked row contains INT_MAX-1",
			lockedNearMax.has_value() && lockedNearMax->contains(kMax - 1)),
		ExpectTrue(
			"near INT_MAX locked row rejects INT_MAX",
			lockedNearMax.has_value() && !lockedNearMax->contains(kMax)),
	});
}

[[nodiscard]] QByteArray SerializeRawAccountsStream(
		qint32 declaredCount,
		const std::vector<qint32> &indices,
		std::optional<qint32> activeSlot = std::nullopt) {
	auto bytes = QByteArray();
	auto out = QDataStream(&bytes, QIODevice::WriteOnly);
	out << declaredCount;
	for (const auto index : indices) {
		out << index;
	}
	if (activeSlot.has_value()) {
		out << *activeSlot;
	}
	return bytes;
}

[[nodiscard]] WiredGram::StoredAccountsReadResult ReadFromBytes(
		const QByteArray &bytes,
		int maxAccounts = WiredGram::kPremiumMaxAccounts) {
	auto in = QDataStream(bytes);
	return WiredGram::ReadStoredAccountsInfo(in, maxAccounts);
}

[[nodiscard]] QString CheckUnconditionalAccountCeiling() {
	constexpr auto kMin = std::numeric_limits<int>::min();
	constexpr auto kMax = std::numeric_limits<int>::max();

	const auto contexts = std::vector<WiredGram::AccountLimitContext>{
		{ .premiumAccounts = 0, .testModeAccounts = 0, .localPremium = false },
		{ .premiumAccounts = 0, .testModeAccounts = 0, .localPremium = true },
		{ .premiumAccounts = 1, .testModeAccounts = 0, .localPremium = false },
		{ .premiumAccounts = 3, .testModeAccounts = 0, .localPremium = false },
		{ .premiumAccounts = 6, .testModeAccounts = 0, .localPremium = false },
		{ .premiumAccounts = 100, .testModeAccounts = 0, .localPremium = false },
		{ .premiumAccounts = 0, .testModeAccounts = 1, .localPremium = false },
		{ .premiumAccounts = 0, .testModeAccounts = 100, .localPremium = false },
		{ .premiumAccounts = 50, .testModeAccounts = 50, .localPremium = true },
		{ .premiumAccounts = -1, .testModeAccounts = -1, .localPremium = false },
		{ .premiumAccounts = kMin, .testModeAccounts = kMax, .localPremium = true },
	};
	for (const auto &context : contexts) {
		if (WiredGram::EffectiveMaxAccounts(context) != 100) {
			return u"EffectiveMaxAccounts did not evaluate to 100"_q;
		}
	}

	return FirstFailure({
		ExpectTrue("kMaxAccounts equals 100", WiredGram::kMaxAccounts == 100),
		ExpectTrue(
			"kPremiumMaxAccounts equals 100",
			WiredGram::kPremiumMaxAccounts == 100),
		ExpectTrue(
			"standard and premium ceilings match",
			WiredGram::kMaxAccounts == WiredGram::kPremiumMaxAccounts),
		ExpectTrue(
			"default EffectiveMaxAccounts equals 100",
			WiredGram::EffectiveMaxAccounts() == 100),
		ExpectTrue(
			"no locked reorder rows at 7 accounts",
			!WiredGram::ComputeLockedAccountPinnedInterval(
				WiredGram::EffectiveMaxAccounts(),
				7).has_value()),
		ExpectTrue(
			"no locked reorder rows at 100 accounts",
			!WiredGram::ComputeLockedAccountPinnedInterval(
				WiredGram::EffectiveMaxAccounts(),
				100).has_value()),
	});
}

[[nodiscard]] QString CheckPremiumMoreAccountsUpsellPredicate() {
	return FirstFailure({
		ExpectTrue(
			"default WiredGram ceilings omit More Accounts upsell",
			!WiredGram::ShouldShowPremiumMoreAccountsUpsell()),
		ExpectTrue(
			"explicit 100 vs 100 omits upsell",
			!WiredGram::ShouldShowPremiumMoreAccountsUpsell(
				WiredGram::kMaxAccounts,
				WiredGram::kPremiumMaxAccounts)),
		ExpectTrue(
			"equal ceilings omit upsell",
			!WiredGram::ShouldShowPremiumMoreAccountsUpsell(100, 100)),
		ExpectTrue(
			"zero ceilings omit upsell",
			!WiredGram::ShouldShowPremiumMoreAccountsUpsell(0, 0)),
		ExpectTrue(
			"standard above premium omits upsell",
			!WiredGram::ShouldShowPremiumMoreAccountsUpsell(101, 100)),
		ExpectTrue(
			"legacy 3 vs 6 would show upsell",
			WiredGram::ShouldShowPremiumMoreAccountsUpsell(3, 6)),
		ExpectTrue(
			"distinct 10 vs 20 would show upsell",
			WiredGram::ShouldShowPremiumMoreAccountsUpsell(10, 20)),
	});
}

[[nodiscard]] QString CheckStorageAccountCountAndIndexBoundaries() {
	using Status = WiredGram::StoredAccountsReadStatus;
	constexpr auto kMin = std::numeric_limits<int>::min();
	constexpr auto kMax = std::numeric_limits<int>::max();

	auto fullSlots = std::vector<int>(100);
	std::iota(fullSlots.begin(), fullSlots.end(), 0);

	auto sevenSlots = std::vector<int>(7);
	std::iota(sevenSlots.begin(), sevenSlots.end(), 0);

	const auto nonContiguousSlots = std::vector<int>{ 99, 0, 42, 7 };
	const auto reusedSlots = std::vector<int>{ 0, 2, 1, 50, 3 };

	auto roundTripBytes = [&](
			const std::vector<int> &slotIndices,
			int activeSlot) {
		auto bytes = QByteArray();
		auto out = QDataStream(&bytes, QIODevice::WriteOnly);
		WiredGram::WriteStoredAccountsInfo(out, slotIndices, activeSlot);
		return ReadFromBytes(bytes);
	};

	const auto readOne = roundTripBytes({ 0 }, 0);
	const auto readSeven = roundTripBytes(sevenSlots, 6);
	const auto readHundred = roundTripBytes(fullSlots, 99);
	const auto readNonContiguous = roundTripBytes(nonContiguousSlots, 42);
	const auto readReused = roundTripBytes(reusedSlots, 1);

	const auto readWithoutActive = ReadFromBytes(
		SerializeRawAccountsStream(2, { 0, 77 }));
	auto truncatedActiveBytes = SerializeRawAccountsStream(1, { 15 });
	truncatedActiveBytes.append(char(0x01));
	truncatedActiveBytes.append(char(0x02));
	const auto readTruncatedActive = ReadFromBytes(truncatedActiveBytes);

	const auto readEmpty = ReadFromBytes(QByteArray());
	const auto readCountZero = ReadFromBytes(SerializeRawAccountsStream(0, {}));
	const auto readCountNeg = ReadFromBytes(SerializeRawAccountsStream(-1, {}));
	const auto readCountMin = ReadFromBytes(
		SerializeRawAccountsStream(kMin, {}));
	const auto readCount101 = ReadFromBytes(
		SerializeRawAccountsStream(101, {}));
	const auto readCountMax = ReadFromBytes(
		SerializeRawAccountsStream(kMax, {}));
	const auto readTruncatedSlots = ReadFromBytes(
		SerializeRawAccountsStream(5, { 0, 1 }));

	const auto readAllInvalid = ReadFromBytes(
		SerializeRawAccountsStream(4, { -5, -1, 100, 999 }, 0));
	const auto readSingleNeg = ReadFromBytes(
		SerializeRawAccountsStream(1, { -1 }, -1));
	const auto readSingleOver = ReadFromBytes(
		SerializeRawAccountsStream(1, { 100 }, 100));
	const auto readMixedInvalid = ReadFromBytes(
		SerializeRawAccountsStream(6, { -1, 0, 100, 7, 101, 99 }, 7));
	const auto readDuplicates = ReadFromBytes(
		SerializeRawAccountsStream(6, { 5, 5, 12, 5, 99, 12 }, 12));
	const auto readDuplicatePair = ReadFromBytes(
		SerializeRawAccountsStream(2, { 4, 4 }, 4));

	auto ninetyNineContiguous = std::vector<int>(99);
	std::iota(ninetyNineContiguous.begin(), ninetyNineContiguous.end(), 0);
	auto ninetyNineWithGap = std::vector<int>();
	ninetyNineWithGap.reserve(99);
	for (auto i = 0; i != 100; ++i) {
		if (i != 42) {
			ninetyNineWithGap.push_back(i);
		}
	}

	return FirstFailure({
		ExpectTrue("count INT_MIN rejected", !WiredGram::IsValidAccountCount(kMin)),
		ExpectTrue("count -1 rejected", !WiredGram::IsValidAccountCount(-1)),
		ExpectTrue("count 0 rejected", !WiredGram::IsValidAccountCount(0)),
		ExpectTrue("count 1 accepted", WiredGram::IsValidAccountCount(1)),
		ExpectTrue("count 3 accepted", WiredGram::IsValidAccountCount(3)),
		ExpectTrue("count 6 accepted", WiredGram::IsValidAccountCount(6)),
		ExpectTrue("count 7 accepted", WiredGram::IsValidAccountCount(7)),
		ExpectTrue("count 99 accepted", WiredGram::IsValidAccountCount(99)),
		ExpectTrue("count 100 accepted", WiredGram::IsValidAccountCount(100)),
		ExpectTrue("count 101 rejected", !WiredGram::IsValidAccountCount(101)),
		ExpectTrue("count INT_MAX rejected", !WiredGram::IsValidAccountCount(kMax)),
		ExpectTrue(
			"count with non-positive limit rejected",
			!WiredGram::IsValidAccountCount(1, 0)),
		ExpectTrue(
			"index INT_MIN rejected",
			!WiredGram::IsValidAccountSlotIndex(kMin)),
		ExpectTrue("index -1 rejected", !WiredGram::IsValidAccountSlotIndex(-1)),
		ExpectTrue("index 0 accepted", WiredGram::IsValidAccountSlotIndex(0)),
		ExpectTrue("index 6 accepted", WiredGram::IsValidAccountSlotIndex(6)),
		ExpectTrue("index 7 accepted", WiredGram::IsValidAccountSlotIndex(7)),
		ExpectTrue("index 99 accepted", WiredGram::IsValidAccountSlotIndex(99)),
		ExpectTrue("index 100 rejected", !WiredGram::IsValidAccountSlotIndex(100)),
		ExpectTrue("index 101 rejected", !WiredGram::IsValidAccountSlotIndex(101)),
		ExpectTrue(
			"index INT_MAX rejected",
			!WiredGram::IsValidAccountSlotIndex(kMax)),
		ExpectTrue(
			"index with non-positive limit rejected",
			!WiredGram::IsValidAccountSlotIndex(0, 0)),
		ExpectTrue(
			"round-trip 1 account",
			readOne.status == Status::Ok
				&& readOne.declaredCount == 1
				&& readOne.slotIndices == std::vector<int>{ 0 }
				&& readOne.activeSlot == 0),
		ExpectTrue(
			"round-trip 7 accounts",
			readSeven.status == Status::Ok
				&& readSeven.declaredCount == 7
				&& readSeven.slotIndices == sevenSlots
				&& readSeven.activeSlot == 6),
		ExpectTrue(
			"round-trip 100 accounts",
			readHundred.status == Status::Ok
				&& readHundred.declaredCount == 100
				&& readHundred.slotIndices == fullSlots
				&& readHundred.activeSlot == 99),
		ExpectTrue(
			"round-trip non-contiguous slots",
			readNonContiguous.status == Status::Ok
				&& readNonContiguous.slotIndices == nonContiguousSlots
				&& readNonContiguous.activeSlot == 42),
		ExpectTrue(
			"round-trip reused slots",
			readReused.status == Status::Ok
				&& readReused.slotIndices == reusedSlots
				&& readReused.activeSlot == 1),
		ExpectTrue(
			"stream without active slot succeeds with empty activeSlot",
			readWithoutActive.status == Status::Ok
				&& readWithoutActive.slotIndices == std::vector<int>{ 0, 77 }
				&& !readWithoutActive.activeSlot.has_value()),
		ExpectTrue(
			"truncated trailing active slot ignored safely",
			readTruncatedActive.status == Status::Ok
				&& readTruncatedActive.slotIndices == std::vector<int>{ 15 }
				&& !readTruncatedActive.activeSlot.has_value()),
		ExpectTrue(
			"empty stream fails with StreamError",
			readEmpty.status == Status::StreamError),
		ExpectTrue(
			"count 0 rejected as InvalidCount",
			readCountZero.status == Status::InvalidCount
				&& readCountZero.declaredCount == 0
				&& readCountZero.slotIndices.empty()),
		ExpectTrue(
			"count -1 rejected as InvalidCount",
			readCountNeg.status == Status::InvalidCount
				&& readCountNeg.declaredCount == -1
				&& readCountNeg.slotIndices.empty()),
		ExpectTrue(
			"count INT_MIN rejected as InvalidCount",
			readCountMin.status == Status::InvalidCount
				&& readCountMin.slotIndices.empty()),
		ExpectTrue(
			"count 101 rejected as InvalidCount",
			readCount101.status == Status::InvalidCount
				&& readCount101.declaredCount == 101
				&& readCount101.slotIndices.empty()),
		ExpectTrue(
			"count INT_MAX rejected as InvalidCount",
			readCountMax.status == Status::InvalidCount
				&& readCountMax.slotIndices.empty()),
		ExpectTrue(
			"truncated slots stream fails with StreamError",
			readTruncatedSlots.status == Status::StreamError),
		ExpectTrue(
			"all invalid indices fail with NoValidSlots",
			readAllInvalid.status == Status::NoValidSlots
				&& readAllInvalid.slotIndices.empty()),
		ExpectTrue(
			"single negative index fails with NoValidSlots",
			readSingleNeg.status == Status::NoValidSlots
				&& readSingleNeg.slotIndices.empty()),
		ExpectTrue(
			"single out-of-range index 100 fails with NoValidSlots",
			readSingleOver.status == Status::NoValidSlots
				&& readSingleOver.slotIndices.empty()),
		ExpectTrue(
			"mixed stream filters negative and out-of-range indices",
			readMixedInvalid.status == Status::Ok
				&& readMixedInvalid.slotIndices == std::vector<int>{ 0, 7, 99 }
				&& readMixedInvalid.activeSlot == 7),
		ExpectTrue(
			"duplicate indices deduplicated preserving first occurrence",
			readDuplicates.status == Status::Ok
				&& readDuplicates.slotIndices == std::vector<int>{ 5, 12, 99 }
				&& readDuplicates.activeSlot == 12),
		ExpectTrue(
			"duplicate pair keeps single slot",
			readDuplicatePair.status == Status::Ok
				&& readDuplicatePair.slotIndices == std::vector<int>{ 4 }
				&& readDuplicatePair.activeSlot == 4),
		ExpectTrue(
			"next slot for empty list is 0",
			WiredGram::FindNextAvailableAccountSlot({}) == 0),
		ExpectTrue(
			"next slot for contiguous 0..2 is 3",
			WiredGram::FindNextAvailableAccountSlot({ 0, 1, 2 }) == 3),
		ExpectTrue(
			"next slot reuses freed gap slot 1",
			WiredGram::FindNextAvailableAccountSlot({ 0, 2, 5 }) == 1),
		ExpectTrue(
			"next slot reuses freed slot 0",
			WiredGram::FindNextAvailableAccountSlot({ 1, 2, 3 }) == 0),
		ExpectTrue(
			"next slot for 0..98 is 99",
			WiredGram::FindNextAvailableAccountSlot(ninetyNineContiguous) == 99),
		ExpectTrue(
			"next slot for 99 slots with gap at 42 is 42",
			WiredGram::FindNextAvailableAccountSlot(ninetyNineWithGap) == 42),
		ExpectTrue(
			"next slot for full 100 slots is empty",
			!WiredGram::FindNextAvailableAccountSlot(fullSlots).has_value()),
		ExpectTrue(
			"next slot ignores invalid/duplicate entries",
			WiredGram::FindNextAvailableAccountSlot({ -1, 0, 0, 100, 2 }) == 1),
		ExpectTrue(
			"next slot with non-positive ceiling is empty",
			!WiredGram::FindNextAvailableAccountSlot({}, 0).has_value()),
	});
}

[[nodiscard]] QString CheckShortcutAndTrayHandlingAboveSixAccounts() {
	return FirstFailure({
		ExpectTrue(
			"shortcut slot count remains 6",
			WiredGram::kAccountSwitchShortcutCount == 6),
		ExpectTrue(
			"negative accounts binds 0 shortcuts",
			WiredGram::AccountShortcutCountForAccounts(-1) == 0),
		ExpectTrue(
			"0 accounts binds 0 shortcuts",
			WiredGram::AccountShortcutCountForAccounts(0) == 0),
		ExpectTrue(
			"3 accounts binds 3 shortcuts",
			WiredGram::AccountShortcutCountForAccounts(3) == 3),
		ExpectTrue(
			"6 accounts binds 6 shortcuts",
			WiredGram::AccountShortcutCountForAccounts(6) == 6),
		ExpectTrue(
			"7 accounts caps shortcuts safely at 6",
			WiredGram::AccountShortcutCountForAccounts(7) == 6),
		ExpectTrue(
			"100 accounts caps shortcuts safely at 6",
			WiredGram::AccountShortcutCountForAccounts(100) == 6),
		ExpectTrue(
			"shortcut index 0 resolves with 100 accounts",
			WiredGram::ResolveAccountShortcutTarget(0, 100) == 0),
		ExpectTrue(
			"shortcut index 5 resolves with 100 accounts",
			WiredGram::ResolveAccountShortcutTarget(5, 100) == 5),
		ExpectTrue(
			"shortcut index 6 rejected with 100 accounts",
			!WiredGram::ResolveAccountShortcutTarget(6, 100).has_value()),
		ExpectTrue(
			"shortcut index 99 rejected with 100 accounts",
			!WiredGram::ResolveAccountShortcutTarget(99, 100).has_value()),
		ExpectTrue(
			"negative shortcut index rejected",
			!WiredGram::ResolveAccountShortcutTarget(-1, 100).has_value()),
		ExpectTrue(
			"shortcut index 2 resolves with 3 accounts",
			WiredGram::ResolveAccountShortcutTarget(2, 3) == 2),
		ExpectTrue(
			"shortcut index 3 rejected when only 3 accounts exist",
			!WiredGram::ResolveAccountShortcutTarget(3, 3).has_value()),
		ExpectTrue(
			"shortcut index 0 rejected when 0 accounts exist",
			!WiredGram::ResolveAccountShortcutTarget(0, 0).has_value()),
		ExpectTrue(
			"shortcut index 0 rejected when shortcutCount is 0",
			!WiredGram::ResolveAccountShortcutTarget(0, 10, 0).has_value()),
		ExpectTrue(
			"tray hides accounts section for -1 accounts",
			WiredGram::TrayAccountsMenuItemCount(-1) == 0),
		ExpectTrue(
			"tray hides accounts section for 0 accounts",
			WiredGram::TrayAccountsMenuItemCount(0) == 0),
		ExpectTrue(
			"tray hides accounts section for 1 account",
			WiredGram::TrayAccountsMenuItemCount(1) == 0),
		ExpectTrue(
			"tray lists 2 accounts",
			WiredGram::TrayAccountsMenuItemCount(2) == 2),
		ExpectTrue(
			"tray lists 6 accounts",
			WiredGram::TrayAccountsMenuItemCount(6) == 6),
		ExpectTrue(
			"tray lists 7 accounts without capping",
			WiredGram::TrayAccountsMenuItemCount(7) == 7),
		ExpectTrue(
			"tray lists 100 accounts without capping",
			WiredGram::TrayAccountsMenuItemCount(100) == 100),
	});
}

[[nodiscard]] std::vector<Check> Checks() {
	return {
		{ "ceiling.unconditional-100", CheckUnconditionalAccountCeiling },
		{
			"upsell.more-accounts-omitted",
			CheckPremiumMoreAccountsUpsellPredicate,
		},
		{
			"storage.count-and-index-boundaries",
			CheckStorageAccountCountAndIndexBoundaries,
		},
		{
			"shortcuts-and-tray.above-six-accounts",
			CheckShortcutAndTrayHandlingAboveSixAccounts,
		},
		{ "erasure.account-counts-0-1-7-105", CheckEraseAccountCounts },
		{ "erasure.orphaned-folders", CheckEraseOrphanedAccountFolders },
		{
			"erasure.unrelated-siblings-preserved",
			CheckUnrelatedSiblingsPreserved,
		},
		{
			"erasure.symlinks-not-traversed",
			CheckSymlinksNotTraversedDestructively,
		},
		{
			"erasure.missing-empty-and-file-dirs",
			CheckMissingEmptyAndFileDataDirs,
		},
		{
			"reorder.interval-contains-bounds",
			CheckReorderIntervalContainsBounds,
		},
		{
			"reorder.pinned-interval-guard",
			CheckPinnedIntervalGuardBoundaries,
		},
	};
}

} // namespace

int main() {
	return Test::NamedChecks::Run(Checks());
}
