#pragma once

#include <cstddef>
#include <exception>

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
}
