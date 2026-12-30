#pragma once

#include "JoinProof.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// Makes a password's key (JoinProof::DeriveKey) on a thread of its own: it takes a good part of a second, which neither the
// game's main thread nor the server's loop has. One at a time; asked for another meanwhile, it makes the newest next. Used
// from one thread. A key still being made as this goes is finished and dropped by its own thread: nobody waits for it.
class KeyMaker
{
public:
	using Derive = std::function<std::optional<JoinProof::Key>(std::string_view, std::span<const std::uint8_t>, std::uint32_t)>;

	explicit KeyMaker(Derive a_derive = {}) :
		derive(a_derive ? std::move(a_derive) : Derive{ &JoinProof::DeriveKey })
	{}

	// The key wanted from now on; nothing happens when it is the one there, or being made.
	void Want(std::string_view a_password, std::span<const std::uint8_t> a_salt, std::uint32_t a_rounds)
	{
		if (wanted && wanted->password == a_password && wanted->rounds == a_rounds && std::ranges::equal(wanted->salt, a_salt)) {
			return;
		}
		wanted = Job{ std::string{ a_password }, { a_salt.begin(), a_salt.end() }, a_rounds };
		made = false;
		key.reset();
		if (!making) {
			Begin();
		}
	}

	// Whether the wanted key's making is over (Get: the key, or none when it could not be made).
	[[nodiscard]] bool Ready()
	{
		if (making && making->done.load(std::memory_order_acquire)) {
			const auto was = std::exchange(making, nullptr);
			if (was->job == wanted) {
				key = was->key;
				made = true;
			} else {
				Begin();
			}
		}
		return made;
	}
	[[nodiscard]] const std::optional<JoinProof::Key>& Get() const { return key; }

	// The key could not be made: the next Want makes it anew, whatever it wants.
	void Failed()
	{
		if (made && !key) {
			wanted.reset();
			made = false;
		}
	}

private:
	struct Job
	{
		std::string               password;
		std::vector<std::uint8_t> salt;
		std::uint32_t             rounds = 0;
		bool                      operator==(const Job&) const = default;
	};
	struct Making
	{
		std::optional<Job>            job;
		std::optional<JoinProof::Key> key;
		std::atomic<bool>             done{ false };
	};

	void Begin()
	{
		try {
			making = std::make_shared<Making>();
			making->job = wanted;
			std::thread([work = making, make = derive] {
				try {
					work->key = make(work->job->password, work->job->salt, work->job->rounds);
				} catch (...) {  // no key could be made: Get says so
				}
				work->done.store(true, std::memory_order_release);
			}).detach();
		} catch (...) {  // no thread or no memory to be had
			making = nullptr;
			made = true;
		}
	}

	Derive                        derive;
	std::optional<Job>            wanted;
	std::shared_ptr<Making>       making;
	bool                          made = false;
	std::optional<JoinProof::Key> key;
};
