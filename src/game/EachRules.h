#pragma once

#include <cstddef>
#include <exception>
#include <utility>

// Things of one list, each done by itself. Pure (no game): tests/LootTests.cpp, tests/AltarTests.cpp.
namespace EachRules
{
	// a_run(one) for each of a_list, in order. One that throws is said (a_failed(one, what)) and left out, and those after it are done
	// all the same: for a list whose place is counted already, which nobody goes through a second time. How many failed.
	template <class List, class Run, class Failed>
	std::size_t Each(const List& a_list, Run&& a_run, Failed&& a_failed)
	{
		std::size_t failed = 0;
		for (const auto& one : a_list) {
			try {
				a_run(one);
			} catch (const std::exception& e) {
				++failed;
				a_failed(one, e.what());
			} catch (...) {
				++failed;
				a_failed(one, "no word why");
			}
		}
		return failed;
	}

	// a_run(one), or a_instead when it throws, which is said: for a list that keeps what it was not answered for. One that threw would
	// stay in it, be tried again, and throw again, with those after it never reached.
	template <class One, class Run, class Failed, class Result>
	Result Or(const One& a_one, Run&& a_run, Failed&& a_failed, Result a_instead)
	{
		try {
			return a_run(a_one);
		} catch (const std::exception& e) {
			a_failed(a_one, e.what());
		} catch (...) {
			a_failed(a_one, "no word why");
		}
		return a_instead;
	}

	// Whether our player is to be told that something was left out: once a session, and at a moment they can read it.
	class Told
	{
	public:
		void NewSession() { said = due = false; }
		void Failed() { due = !said; }
		[[nodiscard]] bool Due()
		{
			said = said || due;
			return std::exchange(due, false);
		}

	private:
		bool said = false;
		bool due = false;
	};
}
