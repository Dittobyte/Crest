// SPDX-License-Identifier: GPL-3.0-or-later
// From Recompia's POSIX shim (Dittobyte/Recompia, runtime/src/os at cc422cb3, GPL-3.0-or-later), trimmed to Linux x86-64 for Crest.
// <ws2tcpip.h> for the POSIX build: getaddrinfo and the inet_* conversions are the BSD ones.
#pragma once
#include "winsock2.h"

// Winsock spells the AI_* flags with a WS prefix in the older headers; both names are accepted here.
#define AI_PASSIVE_ AI_PASSIVE
