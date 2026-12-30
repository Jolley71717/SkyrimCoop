// The session's state as it is set up (common/server/World.h), and what it goes by: the time, the random numbers and the password.

#include "server/World.h"

#include <array>
#include <bit>
#include <format>
#include <stdexcept>
#include <utility>

namespace SessionServer
{
	World::World(const Server::LogFn& a_log, Server::Options& a_options, std::mutex& a_passwordLock, std::vector<std::unique_ptr<ServerTransport>>& a_transports,
		const std::atomic<bool>& a_stopRequested, std::atomic<std::size_t>& a_players, std::function<void(std::string_view, std::string_view)> a_broken) :
		log(a_log),
		options(a_options), passwordLock(a_passwordLock), transports(a_transports), stopRequested(a_stopRequested), players(a_players), Broken(std::move(a_broken))
	{
		if (!options.banFile.empty()) {
			if (const auto wrong = bans.Load(options.banFile); !wrong.empty()) {
				log("server: bans: " + wrong);
			}
			if (bans.Size() != 0) {
				log(std::format("server: {} banned", bans.Size()));
			}
		}
		if (const auto password = passwordNow(); salted && !password.empty()) {
			wantKey(password);
		}
		houses.SetDefault(options.houses, timeNow());
		loot.Restart((std::uint64_t{ random() } << 32) | random());
	}

	Clock::time_point World::timeNow() const
	{
		return options.timeNow ? options.timeNow() : Clock::now();
	}

	bool World::randomBytes(std::span<std::uint8_t> a_out) const
	{
		return options.randomBytes ? options.randomBytes(a_out) : JoinProof::Random(a_out);
	}

	std::uint32_t World::random()
	{
		if (!options.randomBytes) {
			return device();
		}
		std::array<std::uint8_t, 4> bytes{};
		if (!options.randomBytes(bytes)) {
			throw std::runtime_error("no random numbers");
		}
		return std::bit_cast<std::uint32_t>(bytes);
	}

	std::string World::passwordNow()
	{
		std::scoped_lock l{ passwordLock };
		return options.password;
	}

	void World::wantKey(const std::string& a_password)
	{
		if (a_password != keyOf) {
			if (joinKey.Ready() && joinKey.Get()) {
				keyBefore = joinKey.Get();
			}
			keyOf = a_password;
		}
		joinKey.Want(a_password, joinSalt, options.passwordRounds);
	}
}
