// Every decoder of common/Protocol.h on any bytes at all, and what a game does with what they let through
// (tests/MessageReaders.h). The input is one packet, as it comes off the wire.

#include "MessageReaders.h"
#include "Seeds.h"

extern "C" int LLVMFuzzerInitialize(int* a_argc, char*** a_argv)
{
	return Seeds::WriteIfAsked(a_argc, a_argv, [](const Seeds::Bytes& a_packet) { return a_packet; });
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* a_bytes, std::size_t a_size)
{
	const std::span<const std::uint8_t> data{ a_bytes, a_size };
	if (data.empty()) {
		return 0;
	}
	Seeds::Decodes(data);
	if (const auto wrong = MessageReaders::Read(data); !wrong.empty()) {
		std::fprintf(stderr, "FAULT: %s\n", wrong.c_str());
		std::abort();
	}
	return 0;
}
