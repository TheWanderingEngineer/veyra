// C ABI of the Shields engine crate (app/services/shields/rust/src/lib.rs,
// Brave's adblock-rust, MPL-2.0; ADR-0005). Keep both files in sync and bump
// veyra_shields_abi_version() on any change. Use the C++ wrapper in
// engine.h instead of calling these directly.

#pragma once

#include <cstddef>
#include <cstdint>

extern "C" {

struct VeyraShieldsEngine;

// Buffer owned by Rust; release with veyra_shields_bytes_free.
struct VeyraShieldsBytes {
  uint8_t* data;
  size_t len;
  size_t cap;
};

// Borrowed byte string (not NUL-terminated).
struct VeyraShieldsStr {
  const uint8_t* data;
  size_t len;
};

struct VeyraShieldsMatch {
  bool valid;
  bool matched;
  bool block;
  bool exception;
  bool important;
  bool third_party;
  bool redirect;
};

VeyraShieldsEngine* veyra_shields_engine_from_lists(const VeyraShieldsStr* lists,
                                                    size_t count);
VeyraShieldsEngine* veyra_shields_engine_deserialize(const uint8_t* data,
                                                     size_t len);
bool veyra_shields_engine_serialize(const VeyraShieldsEngine* engine,
                                    VeyraShieldsBytes* out);
void veyra_shields_engine_free(VeyraShieldsEngine* engine);
void veyra_shields_bytes_free(VeyraShieldsBytes bytes);
VeyraShieldsMatch veyra_shields_check(const VeyraShieldsEngine* engine,
                                      VeyraShieldsStr url,
                                      VeyraShieldsStr source_url,
                                      VeyraShieldsStr request_type,
                                      VeyraShieldsBytes* redirect_out);
bool veyra_shields_cosmetic(const VeyraShieldsEngine* engine,
                            VeyraShieldsStr url,
                            VeyraShieldsBytes* selectors_out,
                            VeyraShieldsBytes* script_out);
uint32_t veyra_shields_abi_version();

}  // extern "C"
