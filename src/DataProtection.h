#pragma once

#include "PasswordStore.h"

// Windows' own protection of a user's data (CryptProtectData): only this Windows user on this PC can open it again.
namespace DataProtection
{
	[[nodiscard]] const PasswordStore::Vault& ThisUser();
}
