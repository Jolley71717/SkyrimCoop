#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// What Steam says of the accounts that ask to join, handed from the main thread to the server's: only Steam's networking
// functions may be called off the main thread (SteamApi.h). The server asks by id and gets what is known so far; the main
// thread reads the ones asked for. Free of Steam, so it is unit tested (tests/AccountNamesTests.cpp).
class AccountNames
{
public:
	using Clock = std::chrono::steady_clock;

	static constexpr auto READ_EVERY = std::chrono::seconds{ 1 };   // the same account again
	static constexpr auto ASK_EVERY = std::chrono::seconds{ 10 };   // Steam asked again for one it does not know
	static constexpr auto FORGET_AFTER = std::chrono::minutes{ 1 };  // nobody wanted to know
	static constexpr std::size_t MOST = 64;

	struct Account
	{
		std::string         name;         // "": not known
		std::optional<bool> steamFriend;  // on this PC's Steam friends list; none: not looked at yet

		bool operator==(const Account&) const = default;
	};

	// Any thread: what is known of it now. It is read on the main thread's next turn.
	Account Of(std::uint64_t a_id, Clock::time_point a_now)
	{
		const std::scoped_lock held{ lock };
		if (a_id == 0 || (entries.size() >= MOST && !entries.contains(a_id))) {
			return {};
		}
		auto& entry = entries[a_id];
		entry.wanted = a_now;
		return entry.account;
	}

	// The main thread: whom to read now.
	std::vector<std::uint64_t> Due(Clock::time_point a_now)
	{
		const std::scoped_lock     held{ lock };
		std::vector<std::uint64_t> due;
		std::erase_if(entries, [&](const auto& a_entry) { return a_now - a_entry.second.wanted > FORGET_AFTER; });
		for (auto& [id, entry] : entries) {
			if (!entry.read || a_now - *entry.read >= READ_EVERY) {
				entry.read = a_now;
				due.push_back(id);
			}
		}
		return due;
	}

	// The main thread: what Steam said. True when it does not know the name and is to be asked for it.
	bool Read(std::uint64_t a_id, Account a_account, Clock::time_point a_now)
	{
		const std::scoped_lock held{ lock };
		const auto             it = entries.find(a_id);
		if (it == entries.end()) {
			return false;
		}
		auto& entry = it->second;
		if (a_account.name == "[unknown]") {
			a_account.name.clear();  // what Steam says of anybody it does not know
		}
		entry.account = std::move(a_account);
		if (!entry.account.name.empty() || (entry.asked && a_now - *entry.asked < ASK_EVERY)) {
			return false;
		}
		entry.asked = a_now;
		return true;
	}

private:
	struct Entry
	{
		Account                          account;
		Clock::time_point                wanted{};
		std::optional<Clock::time_point> read;
		std::optional<Clock::time_point> asked;
	};
	std::mutex                     lock;
	std::map<std::uint64_t, Entry> entries;
};
