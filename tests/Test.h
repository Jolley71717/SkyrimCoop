#pragma once

// A tiny test framework: TEST("name") { CHECK(...); REQUIRE(...); }. Run SkyrimCoopTests.exe, optionally
// with a word: only tests whose name contains it run. The exit code is the number of failed tests.

#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <functional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Test
{
	struct Case
	{
		const char*           name;
		std::function<void()> body;
		const char*           knownBug = nullptr;  // TEST_KNOWN_BUG: what is wrong, while the test still fails
	};

	inline std::vector<Case>& Cases()
	{
		static std::vector<Case> cases;
		return cases;
	}

	struct Register
	{
		Register(const char* a_name, std::function<void()> a_body, const char* a_knownBug = nullptr) { Cases().push_back({ a_name, std::move(a_body), a_knownBug }); }
	};

	// Thrown by REQUIRE to stop the current test.
	struct Abort
	{};

	// Atomic, like the two below: tests CHECK from their own threads too.
	inline std::atomic<int>& Failures()
	{
		static std::atomic<int> failures{ 0 };
		return failures;
	}

	// A known bug's test is running.
	inline std::atomic<bool>& RunningKnownBug()
	{
		static std::atomic<bool> running{ false };
		return running;
	}

	// Failures of a known bug's KNOWN_CHECKs: the bug itself, still there.
	inline std::atomic<int>& KnownFailures()
	{
		static std::atomic<int> failures{ 0 };
		return failures;
	}

	// Checks made so far, passed or not. A test that made none judged nothing (its loop had nothing in it, it returned
	// before its first CHECK): main.cpp fails it. Checked() says so for one that judges by hand (a Fail in an if) or at
	// compile time.
	inline std::atomic<std::uint64_t>& Checks()
	{
		static std::atomic<std::uint64_t> checks{ 0 };
		return checks;
	}
	inline void Checked() { Checks().fetch_add(1, std::memory_order_relaxed); }

	inline void Fail(const char* a_file, int a_line, const std::string& a_what)
	{
		++Failures();
		std::printf("  FAILED %s:%d: %s\n", a_file, a_line, a_what.c_str());
		std::fflush(stdout);  // stdout is buffered (tests/main.cpp): a crash right after would lose the line
	}

	// A KNOWN_CHECK failed: in a known bug's test that is the bug, anywhere else a plain failure.
	inline void FailKnown(const char* a_file, int a_line, const std::string& a_what)
	{
		if (!RunningKnownBug()) {
			Fail(a_file, a_line, a_what);
			return;
		}
		++KnownFailures();
		std::printf("  still fails %s:%d: %s\n", a_file, a_line, a_what.c_str());
		std::fflush(stdout);
	}

	// A test's own line (a seed, a measurement, what a limit hit): printed like printf and flushed at once, as the
	// failure lines are. stdout is buffered (tests/main.cpp) and a crash ends the run without flushing it, so a line
	// printed with printf just before a crash was lost, and the seed that would repeat the crash with it; in a log of
	// stdout and stderr together it also came after the "CRASHED in" line when it did come. Tests print with this, not
	// with printf.
#if defined(__GNUC__) || defined(__clang__)
	__attribute__((format(printf, 1, 2)))
#endif
	inline void Print(const char* a_format, ...)
	{
		std::va_list args;
		va_start(args, a_format);
		std::vprintf(a_format, args);
		va_end(args);
		std::fflush(stdout);
	}

	// A file name in the temp folder that no other test, and no other run of the tests going on at the
	// same time, uses.
	inline std::filesystem::path TempPath(std::string_view a_stem, std::string_view a_extension)
	{
		std::random_device random;
		const auto         unique = (static_cast<std::uint64_t>(random()) << 32) | random();
		return std::filesystem::temp_directory_path() / std::format("{}-{:016x}{}", a_stem, unique, a_extension);
	}

	// MUST's: what a pointer or an optional holds. With nothing in it the test fails and stops.
	template <class T>
	decltype(auto) Must(T&& a_value, const char* a_file, int a_line, const char* a_expr)
	{
		Checked();
		if (!a_value) {
			Fail(a_file, a_line, a_expr);
			throw Abort{};
		}
		return *std::forward<T>(a_value);
	}
}

#define TEST_CONCAT2(a, b) a##b
#define TEST_CONCAT(a, b) TEST_CONCAT2(a, b)
#define TEST(name)                                                                                   \
	static void TEST_CONCAT(test_body_, __LINE__)();                                                 \
	static const Test::Register TEST_CONCAT(test_reg_, __LINE__){ name, TEST_CONCAT(test_body_, __LINE__) }; \
	static void TEST_CONCAT(test_body_, __LINE__)()

// A test of a bug not fixed yet: written for the right behaviour, so today it fails. The bug's symptom
// is checked with KNOWN_CHECK, whose failures are printed but not counted. Any other failure in it (a
// CHECK, a REQUIRE, an exception) counts as usual, and so does the symptom going away, until the mark
// is taken off.
#define TEST_KNOWN_BUG(name, bug)                                                                    \
	static void TEST_CONCAT(test_body_, __LINE__)();                                                 \
	static const Test::Register TEST_CONCAT(test_reg_, __LINE__){ name, TEST_CONCAT(test_body_, __LINE__), bug }; \
	static void TEST_CONCAT(test_body_, __LINE__)()

// Records a failure and carries on.
#define CHECK(expr)                                         \
	do {                                                    \
		Test::Checked();                                    \
		if (!(expr)) {                                      \
			Test::Fail(__FILE__, __LINE__, #expr);          \
		}                                                   \
	} while (false)

// The symptom of a known bug (TEST_KNOWN_BUG): expected to fail until the bug is fixed.
#define KNOWN_CHECK(expr)                                   \
	do {                                                    \
		Test::Checked();                                    \
		if (!(expr)) {                                      \
			Test::FailKnown(__FILE__, __LINE__, #expr);     \
		}                                                   \
	} while (false)

// Records a failure and stops this test.
#define REQUIRE(expr)                                       \
	do {                                                    \
		Test::Checked();                                    \
		if (!(expr)) {                                      \
			Test::Fail(__FILE__, __LINE__, #expr);          \
			throw Test::Abort{};                            \
		}                                                   \
	} while (false)

// What a pointer or an optional holds, for one looked up or decoded in the same line: MUST(book.Find(1)).open. With nothing
// in it the test is failed and stopped, where -> would end the whole program and the tests after it would not run. Of a
// temporary it holds to the end of the line only: not for the range of a for.
#define MUST(...) Test::Must(__VA_ARGS__, __FILE__, __LINE__, #__VA_ARGS__)
