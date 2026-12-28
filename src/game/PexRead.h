#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// A compiled script (.pex) of Skyrim's, read: its functions, each with its state, its parameters and its instructions, and the
// types its variables are of. For the rules that ask what a script does before it runs (src/game/TriggerScripts.h). Free of the
// game (tests/TriggerScriptTests.cpp). Big-endian, unlike Fallout 4's. Any byte that does not fit ends the read with nothing:
// a script half read would be judged by half of what it does.
namespace PexRead
{
	// Papyrus names are not case-sensitive (a compiled script keeps the case its author wrote).
	[[nodiscard]] constexpr char Lower(char a_c) { return a_c >= 'A' && a_c <= 'Z' ? static_cast<char>(a_c - 'A' + 'a') : a_c; }
	[[nodiscard]] constexpr bool Same(std::string_view a_a, std::string_view a_b)
	{
		if (a_a.size() != a_b.size()) {
			return false;
		}
		for (std::size_t i = 0; i < a_a.size(); ++i) {
			if (Lower(a_a[i]) != Lower(a_b[i])) {
				return false;
			}
		}
		return true;
	}
	[[nodiscard]] constexpr bool Starts(std::string_view a_text, std::string_view a_with) { return a_text.size() >= a_with.size() && Same(a_text.substr(0, a_with.size()), a_with); }
	[[nodiscard]] inline std::string Lowered(std::string_view a_text)
	{
		std::string out{ a_text };
		for (auto& c : out) {
			c = Lower(c);
		}
		return out;
	}

	enum Op : std::uint8_t
	{
		kNop = 0,
		kAssign = 13,
		kCast = 14,
		kJump = 20,
		kJumpIf = 21,
		kJumpUnless = 22,
		kCallMethod = 23,  // function, on, result, then the arguments
		kCallParent = 24,  // function, result, then the arguments
		kCallStatic = 25,  // type, function, result, then the arguments
		kReturn = 26,
		kPropGet = 28,     // property, on, result
		kPropSet = 29,     // property, on, value
		kArrayGet = 32,    // result, array, place
		kArraySet = 33,    // array, place, value
		kArrayFind = 34,   // array, result, value, from
		kArrayFindLast = 35,
		kLastOp = 35,
	};

	struct Instruction
	{
		std::uint8_t             op = 0;
		std::vector<std::string> args;  // a name; a text, a number or a truth value reads as ""
		std::vector<std::int32_t> numbers{};  // of each argument: a whole number's value, -1 for anything else
		std::vector<std::int8_t>  truths{};   // of each argument: a truth value's, 0 or 1; -1 for anything else
	};

	struct Named
	{
		std::string name;
		std::string type;
	};

	struct Function
	{
		std::string              name;
		std::string              state;   // empty: the empty state
		std::vector<Named>       params;  // in order
		std::vector<Named>       locals;
		std::vector<Instruction> code;    // none: a native function, or an event nobody wrote
	};

	struct Script
	{
		std::string           name;
		std::string           parent;
		std::vector<Named>    variables;  // and properties
		std::vector<Function> functions;  // of every state
	};

	namespace detail
	{
		inline constexpr std::size_t FIXED[] = { 0, 3, 3, 3, 3, 3, 3, 3, 3, 3, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 1, 2, 2, 3, 2, 3, 1, 3, 3, 3, 2, 2, 3, 3, 4, 4 };
		static_assert(std::size(FIXED) == kLastOp + 1);

		class Bytes
		{
		public:
			explicit Bytes(std::span<const std::uint8_t> a_data) : data(a_data) {}

			std::uint64_t Number(std::size_t a_size)
			{
				if (!Has(a_size)) {
					return 0;
				}
				std::uint64_t out = 0;
				for (std::size_t i = 0; i < a_size; ++i) {
					out = out << 8 | data[at++];
				}
				return out;
			}
			std::uint8_t  U8() { return static_cast<std::uint8_t>(Number(1)); }
			std::uint16_t U16() { return static_cast<std::uint16_t>(Number(2)); }
			void          Skip(std::size_t a_size)
			{
				if (Has(a_size)) {
					at += a_size;
				}
			}
			std::string Text()
			{
				const std::size_t length = U16();
				if (!Has(length)) {
					return {};
				}
				std::string out(reinterpret_cast<const char*>(data.data() + at), length);
				at += length;
				return out;
			}
			std::string Name()
			{
				const auto index = U16();
				if (failed || index >= names.size()) {
					failed = true;
					return {};
				}
				return names[index];
			}
			// A value: a name's text, "" for any other. a_number: a whole number's, for a call's count of arguments; a_truth: a truth value's.
			std::string Value(std::uint32_t* a_number = nullptr, std::int8_t* a_truth = nullptr)
			{
				switch (U8()) {
				case 0:
					return {};
				case 1:
					return Name();
				case 2:
					Name();
					return {};
				case 3:
					{
						const auto n = static_cast<std::uint32_t>(Number(4));
						if (a_number) {
							*a_number = n;
						}
						return {};
					}
				case 4:
					Skip(4);
					return {};
				case 5:
					{
						const auto truth = U8();
						if (a_truth) {
							*a_truth = truth != 0 ? 1 : 0;
						}
						return {};
					}
				default:
					failed = true;
					return {};
				}
			}

			void Argument(Instruction& a_to)
			{
				std::uint32_t number = 0xFFFFFFFF;
				std::int8_t   truth = -1;
				a_to.args.push_back(Value(&number, &truth));
				a_to.truths.push_back(truth);
				a_to.numbers.push_back(static_cast<std::int32_t>(number));
			}

			std::vector<std::string> names;
			bool                     failed = false;

		private:
			bool Has(std::size_t a_size)
			{
				if (failed || data.size() - at < a_size) {
					failed = true;
				}
				return !failed;
			}

			std::span<const std::uint8_t> data;
			std::size_t                   at = 0;
		};

		inline Function ReadFunction(Bytes& a_in)
		{
			Function out;
			a_in.Skip(2 + 2 + 4 + 1);  // the type it returns, its text, its flags
			for (auto n = a_in.U16(); n > 0 && !a_in.failed; --n) {
				auto name = a_in.Name();
				out.params.push_back({ std::move(name), a_in.Name() });
			}
			for (auto n = a_in.U16(); n > 0 && !a_in.failed; --n) {
				auto name = a_in.Name();
				out.locals.push_back({ std::move(name), a_in.Name() });
			}
			for (auto n = a_in.U16(); n > 0 && !a_in.failed; --n) {
				Instruction i{ .op = a_in.U8() };
				if (i.op > kLastOp) {
					a_in.failed = true;
					break;
				}
				for (std::size_t k = 0; k < FIXED[i.op]; ++k) {
					a_in.Argument(i);
				}
				if (i.op == kCallMethod || i.op == kCallParent || i.op == kCallStatic) {
					std::uint32_t more = 0;
					a_in.Value(&more);
					for (; more > 0 && !a_in.failed; --more) {
						a_in.Argument(i);
					}
				}
				out.code.push_back(std::move(i));
			}
			return out;
		}
	}

	// The file's script (a file holds one), or nothing for bytes that are not one whole.
	[[nodiscard]] inline std::optional<Script> Read(std::span<const std::uint8_t> a_file)
	{
		detail::Bytes in{ a_file };
		if (in.Number(4) != 0xFA57C0DE) {
			return std::nullopt;
		}
		in.Skip(1 + 1 + 2 + 8);  // its versions, the game, when it was compiled
		in.Text();
		in.Text();
		in.Text();
		for (auto n = in.U16(); n > 0 && !in.failed; --n) {
			in.names.push_back(in.Text());
		}
		if (in.U8() != 0) {  // what a debugger reads
			in.Skip(8);
			for (auto n = in.U16(); n > 0 && !in.failed; --n) {
				in.Skip(2 + 2 + 2 + 1);
				in.Skip(std::size_t{ 2 } * in.U16());
			}
		}
		in.Skip(std::size_t{ 3 } * in.U16());  // the user flags' names
		if (in.U16() == 0 || in.failed) {
			return std::nullopt;
		}
		Script out;
		out.name = in.Name();
		in.Skip(4);
		out.parent = in.Name();
		in.Skip(2 + 4 + 2);  // its text, its flags, the state it starts in
		for (auto n = in.U16(); n > 0 && !in.failed; --n) {
			auto name = in.Name();
			out.variables.push_back({ std::move(name), in.Name() });
			in.Skip(4);
			in.Value();
		}
		for (auto n = in.U16(); n > 0 && !in.failed; --n) {
			auto name = in.Name();
			out.variables.push_back({ std::move(name), in.Name() });
			in.Skip(2 + 4);
			const auto flags = in.U8();
			if ((flags & 4) != 0) {
				in.Skip(2);  // an automatic one: its variable
				continue;
			}
			if ((flags & 1) != 0) {
				detail::ReadFunction(in);
			}
			if ((flags & 2) != 0) {
				detail::ReadFunction(in);
			}
		}
		for (auto n = in.U16(); n > 0 && !in.failed; --n) {
			const auto state = in.Name();
			for (auto f = in.U16(); f > 0 && !in.failed; --f) {
				auto name = in.Name();
				auto function = detail::ReadFunction(in);
				function.name = std::move(name);
				function.state = state;
				out.functions.push_back(std::move(function));
			}
		}
		if (in.failed) {
			return std::nullopt;
		}
		return out;
	}
}
