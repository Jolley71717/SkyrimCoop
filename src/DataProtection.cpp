#include "DataProtection.h"

#include <Windows.h>  // before dpapi.h, which needs it

#include <dpapi.h>

namespace DataProtection
{
	namespace
	{
		template <class Call>
		std::optional<std::string> Run(std::string_view a_bytes, Call a_call)
		{
			std::string bytes{ a_bytes };
			DATA_BLOB   in{ static_cast<DWORD>(bytes.size()), reinterpret_cast<BYTE*>(bytes.data()) };
			DATA_BLOB   out{};
			const bool  done = a_call(in, out);
			::SecureZeroMemory(bytes.data(), bytes.size());
			if (!done) {
				return std::nullopt;
			}
			std::string result{ reinterpret_cast<const char*>(out.pbData), out.cbData };
			::SecureZeroMemory(out.pbData, out.cbData);
			::LocalFree(out.pbData);
			return result;
		}
	}

	const PasswordStore::Vault& ThisUser()
	{
		static const PasswordStore::Vault vault{
			.protect = [](std::string_view a_bytes) {
				return Run(a_bytes, [](DATA_BLOB& a_in, DATA_BLOB& a_out) {
					return ::CryptProtectData(&a_in, L"SkyrimCoop", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &a_out) != FALSE;
				});
			},
			.open = [](std::string_view a_bytes) {
				return Run(a_bytes, [](DATA_BLOB& a_in, DATA_BLOB& a_out) {
					return ::CryptUnprotectData(&a_in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &a_out) != FALSE;
				});
			},
		};
		return vault;
	}
}
