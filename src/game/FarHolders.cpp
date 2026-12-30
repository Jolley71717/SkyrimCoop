#include "game/FarHolders.h"

#include "FormIds.h"
#include "Platform.h"
#include "game/LoadOrder.h"
#include "game/PluginRecords.h"

#include <fstream>

namespace FarHolders
{
	namespace
	{
		constexpr auto        ASK_EVERY = std::chrono::seconds(10);
		constexpr std::size_t BLOCK = 1u << 20;

		// The tick's alone.
		std::unordered_map<std::uint32_t, bool>              known;  // whether it never comes
		std::unordered_map<std::uint32_t, Clock::time_point> since;  // far and not asked about: first seen so
		Clock::time_point                                    nextAsk{};

		std::atomic<bool>                                         busy{ false };
		std::mutex                                                answerLock;
		std::optional<std::unordered_map<std::uint32_t, bool>> answer;  // under answerLock

		// Forward only and buffered: a file is read once, most of it jumped over.
		class Reader
		{
		public:
			explicit Reader(const std::filesystem::path& a_path) :
				file(a_path, std::ios::binary | std::ios::ate), length(file ? static_cast<std::uint64_t>(file.tellg()) : 0), block(BLOCK) {}

			[[nodiscard]] std::uint64_t Length() const { return length; }

			bool Read(std::uint64_t a_at, void* a_to, std::size_t a_count)
			{
				if (a_at > length || a_count > length - a_at) {
					return false;
				}
				if (a_count > BLOCK) {
					file.seekg(static_cast<std::streamoff>(a_at));
					return static_cast<bool>(file.read(static_cast<char*>(a_to), static_cast<std::streamsize>(a_count)));
				}
				if (a_at < start || a_at + a_count > start + held) {
					const auto n = static_cast<std::size_t>((std::min)(static_cast<std::uint64_t>(BLOCK), length - a_at));
					held = 0;
					file.seekg(static_cast<std::streamoff>(a_at));
					if (!file.read(block.data(), static_cast<std::streamsize>(n))) {
						return false;
					}
					start = a_at;
					held = n;
				}
				std::memcpy(a_to, block.data() + (a_at - start), a_count);
				return true;
			}

		private:
			std::ifstream     file;
			std::uint64_t     length = 0;
			std::vector<char> block;
			std::uint64_t     start = 0;
			std::size_t       held = 0;
		};

		void Ask(const std::vector<std::string>& a_files, const std::map<PluginRecords::Name, std::uint32_t>& a_names)
		{
			const auto            began = Clock::now();
			PluginRecords::Wanted wanted;
			for (const auto& [name, id] : a_names) {
				wanted.emplace(name, PluginRecords::Said::kNothing);
			}
			for (const auto& name : a_files) {
				Reader reader{ Platform::GamePath("Data/" + name) };
				if (!PluginRecords::Look(name, reader.Length(), [&](std::uint64_t a_at, void* a_to, std::size_t a_count) { return reader.Read(a_at, a_to, a_count); }, wanted)) {
					logs::warn("Loot: {} could not be read to its end: the holders that are not here go on waiting", name);
					return;
				}
			}
			std::unordered_map<std::uint32_t, bool> out;
			std::size_t                             never = 0;
			for (const auto& [name, said] : wanted) {
				const bool gone = said != PluginRecords::Said::kThere;
				never += gone ? 1 : 0;
				out.emplace(a_names.at(name), gone);
			}
			logs::info("Loot: {} holder(s) not in memory looked up in {} plugin(s) in {} ms: {} never come", out.size(), a_files.size(),
				std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - began).count(), never);
			std::lock_guard guard{ answerLock };
			answer = std::move(out);
		}

		// The load order's files, each after its masters: the full and light ones as the game has them in one list.
		std::vector<std::string> Files()
		{
			std::vector<std::string> out;
			if (const auto data = RE::TESDataHandler::GetSingleton()) {
				for (const auto file : data->files) {
					if (file && file->compileIndex != 0xFF) {
						out.emplace_back(file->GetFilename());
					}
				}
			}
			return out;
		}

		void Start(const std::vector<std::uint32_t>& a_ids)
		{
			auto       files = Files();
			const auto order = LoadOrder::Read();
			if (files.size() != order.full.size() + order.light.size()) {
				return;  // the two lists don't agree: nothing may be concluded
			}
			std::map<PluginRecords::Name, std::uint32_t> names;
			for (const auto id : a_ids) {
				if (const auto place = FormIds::PlaceOf(id)) {
					const auto& list = place->light ? order.light : order.full;
					if (place->index < list.size()) {
						names.emplace(PluginRecords::Name{ Protocol::LowerPluginName(list[place->index]), id & (place->light ? FormIds::LIGHT_LOCAL : FormIds::FULL_LOCAL) }, id);
					}
				}
			}
			if (names.empty()) {
				return;
			}
			busy = true;
			try {
				std::thread{ [files = std::move(files), names = std::move(names)] {
					try {
						Ask(files, names);
					} catch (const std::exception& e) {
						logs::error("Loot: looking up the holders that are not here failed: {}", e.what());
					}
					busy = false;
				} }.detach();
			} catch (const std::exception& e) {
				busy = false;
				logs::error("Loot: couldn't start looking up the holders that are not here ({})", e.what());
			}
		}
	}

	std::vector<std::uint32_t> Never(Clock::time_point a_now, const std::function<std::vector<std::uint32_t>()>& a_far)
	{
		std::vector<std::uint32_t> never;
		if (a_now < nextAsk) {
			return never;
		}
		nextAsk = a_now + ASK_EVERY;
		{
			std::lock_guard guard{ answerLock };
			if (answer) {
				known.merge(*answer);
				answer.reset();
			}
		}
		std::unordered_map<std::uint32_t, Clock::time_point> still;
		bool                                                 due = false;
		std::vector<std::uint32_t>                           ask;
		for (const auto id : a_far()) {
			if (const auto it = known.find(id); it != known.end()) {
				if (it->second) {
					never.push_back(id);
				}
				continue;
			}
			const auto it = since.find(id);
			const auto first = it != since.end() ? it->second : a_now;
			still.emplace(id, first);
			due = due || a_now - first >= FIRST_LOOK;
			ask.push_back(id);
		}
		since = std::move(still);
		if ((due || ask.size() >= MANY) && !busy) {
			for (auto& [id, first] : since) {
				first = a_now;  // a reading that says nothing is tried again after as long
			}
			Start(ask);
		}
		return never;
	}
}
