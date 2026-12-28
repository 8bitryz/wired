/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_files.h"

#include "base/basic_types.h"
#include "tests/test_named_checks.hpp"

#include <rpl/lifetime.h>
#include <rpl/variable.h>

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QTemporaryDir>

#include <vector>

namespace {

using Test::NamedChecks::Check;
using Test::NamedChecks::FirstFailure;

[[nodiscard]] QString ExpectTrue(const char *label, bool condition) {
	return condition
		? QString()
		: QString::fromUtf8(label) + u": expected true"_q;
}

[[nodiscard]] QString CheckWriteAndReadRoundTrip() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto path = tempDir.filePath(u"sample.bin"_q);
	const auto payload = "wiredgram-round-trip-payload"_q;
	auto writeError = QString();
	if (!WiredGram::WriteFileAtomic(path, payload, &writeError)) {
		return u"WriteFileAtomic failed: "_q + writeError;
	}
	auto loaded = QByteArray();
	auto readError = QString();
	if (!WiredGram::ReadFileBytes(path, loaded, &readError)) {
		return u"ReadFileBytes failed: "_q + readError;
	}
	return FirstFailure({
		ExpectTrue("write error cleared", writeError.isEmpty()),
		ExpectTrue("read error cleared", readError.isEmpty()),
		ExpectTrue("payload matches", loaded == payload),
	});
}

[[nodiscard]] QString CheckWriteCreatesParentDirectories() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto path = tempDir.filePath(u"nested/a/b/settings.json"_q);
	const auto payload = "{\"version\":1}"_q;
	auto error = QString();
	if (!WiredGram::WriteFileAtomic(path, payload, &error)) {
		return u"WriteFileAtomic nested failed: "_q + error;
	}
	auto loaded = QByteArray();
	if (!WiredGram::ReadFileBytes(path, loaded, &error)) {
		return u"ReadFileBytes nested failed: "_q + error;
	}
	return ExpectTrue("nested payload matches", loaded == payload);
}

[[nodiscard]] QString CheckAtomicReplaceLeavesNoTempFiles() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto path = tempDir.filePath(u"state.json"_q);
	auto error = QString();
	if (!WiredGram::WriteFileAtomic(path, "first-version"_q, &error)) {
		return u"initial write failed: "_q + error;
	}
	const auto updated = "second-version-replaced"_q;
	if (!WiredGram::WriteFileAtomic(path, updated, &error)) {
		return u"replacement write failed: "_q + error;
	}
	auto loaded = QByteArray();
	if (!WiredGram::ReadFileBytes(path, loaded, &error)) {
		return u"read after replace failed: "_q + error;
	}
	const auto entries = QDir(tempDir.path()).entryList(
		QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot);
	return FirstFailure({
		ExpectTrue("updated payload matches", loaded == updated),
		ExpectTrue("single file in directory", entries.size() == 1),
		ExpectTrue(
			"only target file remains",
			entries.size() == 1 && entries.front() == u"state.json"_q),
	});
}

[[nodiscard]] QString CheckErrorsOnInvalidPaths() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto subdirPath = tempDir.filePath(u"existing_dir"_q);
	if (!QDir().mkpath(subdirPath)) {
		return u"failed to create subdirectory fixture"_q;
	}

	auto emptyWriteError = QString();
	const auto emptyWriteOk = WiredGram::WriteFileAtomic(
		QString(),
		"data"_q,
		&emptyWriteError);

	auto dirWriteError = QString();
	const auto dirWriteOk = WiredGram::WriteFileAtomic(
		subdirPath,
		"data"_q,
		&dirWriteError);

	auto staleOut = "stale-bytes"_q;
	auto missingReadError = QString();
	const auto missingReadOk = WiredGram::ReadFileBytes(
		tempDir.filePath(u"does_not_exist.bin"_q),
		staleOut,
		&missingReadError);

	auto emptyReadError = QString();
	const auto emptyReadOk = WiredGram::ReadFileBytes(
		QString(),
		staleOut,
		&emptyReadError);

	return FirstFailure({
		ExpectTrue("empty write rejected", !emptyWriteOk),
		ExpectTrue("empty write sets error", !emptyWriteError.isEmpty()),
		ExpectTrue("directory write rejected", !dirWriteOk),
		ExpectTrue("directory write sets error", !dirWriteError.isEmpty()),
		ExpectTrue("missing read rejected", !missingReadOk),
		ExpectTrue("missing read clears output", staleOut.isEmpty()),
		ExpectTrue("missing read sets error", !missingReadError.isEmpty()),
		ExpectTrue("empty read rejected", !emptyReadOk),
		ExpectTrue("empty read sets error", !emptyReadError.isEmpty()),
	});
}

[[nodiscard]] QString CheckRplVariableAndLifetime() {
	auto value = rpl::variable<int>(1);
	auto seen = std::vector<int>();
	{
		auto lifetime = rpl::lifetime();
		value.value() | rpl::on_next([&](int next) {
			seen.push_back(next);
		}, lifetime);
		value = 1;
		value = 2;
		value = 5;
	}
	value = 9;
	const auto expected = std::vector<int>{ 1, 2, 5 };
	return FirstFailure({
		ExpectTrue("observed sequence matches", seen == expected),
		ExpectTrue("current value updated", value.current() == 9),
	});
}

[[nodiscard]] QString CheckNamedChecksAndTempCleanup() {
	const auto noFailure = FirstFailure({ QString(), QString() });
	const auto firstFailure = FirstFailure({
		QString(),
		u"first-problem"_q,
		u"second-problem"_q,
	});

	auto createdDirPath = QString();
	{
		auto tempDir = QTemporaryDir();
		if (!tempDir.isValid()) {
			return u"failed to create scoped temporary directory"_q;
		}
		createdDirPath = tempDir.path();
		auto error = QString();
		if (!WiredGram::WriteFileAtomic(
				tempDir.filePath(u"ephemeral.txt"_q),
				"ephemeral"_q,
				&error)) {
			return u"WriteFileAtomic ephemeral failed: "_q + error;
		}
	}

	return FirstFailure({
		ExpectTrue("FirstFailure empty on pass", noFailure.isEmpty()),
		ExpectTrue(
			"FirstFailure picks first failure",
			firstFailure == u"first-problem"_q),
		ExpectTrue(
			"temporary directory removed after scope",
			!QFileInfo::exists(createdDirPath)),
	});
}

[[nodiscard]] std::vector<Check> Checks() {
	return {
		{ "files.write-and-read-round-trip", CheckWriteAndReadRoundTrip },
		{
			"files.write-creates-parent-dirs",
			CheckWriteCreatesParentDirectories,
		},
		{
			"files.atomic-replace-leaves-no-temp-files",
			CheckAtomicReplaceLeavesNoTempFiles,
		},
		{ "files.error-on-invalid-paths", CheckErrorsOnInvalidPaths },
		{ "harness.rpl-variable-and-lifetime", CheckRplVariableAndLifetime },
		{
			"harness.named-checks-and-temp-cleanup",
			CheckNamedChecksAndTempCleanup,
		},
	};
}

} // namespace

int main() {
	return Test::NamedChecks::Run(Checks());
}
