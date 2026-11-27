// veyra://vault-file/ (VAULT_SPEC §11.5): Veyra Vault's file viewer origin. Serves a node's content
// (n/<id>/<version>/<name>), a kept version (v/...), a stash item (s/<id>/<name>) and thumbnails (t/..., ts/...)
// decrypted chunk by chunk on demand, with HTTP Range (video seeking), from an allow-list of MIME types, under a
// strict CSP, nothing plaintext on disk. No bridge (not an internal page). Registered on every normal profile's
// request context, never on the private windows' one. Subresource loads only from veyra://vault, veyra://ui and
// veyra://vault-file itself; navigations only by Veyra (OnBeforeBrowse).
// Covers: VLT-015, VLT-016

#pragma once

#include "include/cef_request_context.h"

namespace veyra::vault {

// UI thread. Idempotent per context.
void RegisterVaultFileScheme(CefRefPtr<CefRequestContext> context);

}  // namespace veyra::vault
