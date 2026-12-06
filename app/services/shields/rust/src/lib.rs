// C ABI over Brave's adblock-rust engine for Veyra Shields (ADR-0005).
//
// The C++ side is app/services/shields/shields_ffi.h (keep both in sync).
// Every entry point catches panics, so a bug in the engine can never unwind
// into C++ (REL-004: Shields failures never prevent browsing); a panic is
// reported as "no engine" / "no match".
//
// Threading: an engine is immutable after creation. adblock is built without
// its "single-thread" feature, so `Engine` is Send + Sync (its regex cache is
// behind a Mutex) and may be queried from any thread at the same time.

use std::panic::{catch_unwind, AssertUnwindSafe};
use std::slice;

use adblock::lists::{FilterSet, ParseOptions};
use adblock::request::Request;
use adblock::resources::{MimeType, PermissionMask, Resource, ResourceType};
use adblock::Engine;
use base64::Engine as _;

mod scriptlets;

/// Opaque engine handle.
pub struct VeyraShieldsEngine {
    engine: Engine,
}

/// A byte buffer owned by Rust. Free with `veyra_shields_bytes_free`.
#[repr(C)]
pub struct VeyraShieldsBytes {
    pub data: *mut u8,
    pub len: usize,
    pub cap: usize,
}

impl VeyraShieldsBytes {
    const EMPTY: VeyraShieldsBytes = VeyraShieldsBytes {
        data: std::ptr::null_mut(),
        len: 0,
        cap: 0,
    };
    fn from_vec(v: Vec<u8>) -> Self {
        let mut v = std::mem::ManuallyDrop::new(v);
        VeyraShieldsBytes {
            data: v.as_mut_ptr(),
            len: v.len(),
            cap: v.capacity(),
        }
    }
}

/// A borrowed UTF-8 (or arbitrary) byte string from C++.
#[repr(C)]
pub struct VeyraShieldsStr {
    pub data: *const u8,
    pub len: usize,
}

/// Result of a network check.
#[repr(C)]
#[derive(Default)]
pub struct VeyraShieldsMatch {
    /// The request could be parsed and checked.
    pub valid: bool,
    /// A blocking rule matched (may be overridden by an exception).
    pub matched: bool,
    /// The request should be blocked (important, or matched without exception).
    pub block: bool,
    /// An exception rule matched.
    pub exception: bool,
    /// The matching rule had `$important`.
    pub important: bool,
    /// The request is third-party relative to the source URL (eTLD+1).
    pub third_party: bool,
    /// A redirect resource (data: URL) was written to the out buffer.
    pub redirect: bool,
}

unsafe fn as_str<'a>(s: &VeyraShieldsStr) -> Option<&'a str> {
    if s.data.is_null() {
        return if s.len == 0 { Some("") } else { None };
    }
    std::str::from_utf8(slice::from_raw_parts(s.data, s.len)).ok()
}

fn b64(data: &[u8]) -> String {
    base64::engine::general_purpose::STANDARD.encode(data)
}

// 1x1 transparent GIF and small transparent PNGs (uBO resource names).
const GIF_1X1: &[u8] = &[
    0x47, 0x49, 0x46, 0x38, 0x39, 0x61, 0x01, 0x00, 0x01, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xff, 0xff, 0xff, 0x21, 0xf9, 0x04, 0x01, 0x00, 0x00, 0x00, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x01, 0x00, 0x00, 0x02, 0x02, 0x44, 0x01, 0x00, 0x3b,
];
const PNG_2X2: &str = "iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAYAAABytg0kAAAAC0lEQVQI12NgQAcAABIAAe+JVKQAAAAASUVORK5CYII=";
const PNG_3X2: &str = "iVBORw0KGgoAAAANSUhEUgAAAAMAAAACCAYAAACddGYaAAAAC0lEQVQI12NgwAUAABoAASRETuUAAAAASUVORK5CYII=";
const PNG_32X32: &str = "iVBORw0KGgoAAAANSUhEUgAAACAAAAAgCAYAAABzenr0AAAAGklEQVRYw+3BAQ0AAADCoPdPbQ8HFAAAAMBvAhQgAAGLEXrUAAAAAElFTkSuQmCC";

/// Every resource: the small binary/text redirect set below, Veyra's own
/// redirect stand-ins (js/redirects.js) and the scriptlet library (SHLD-006).
fn redirect_resources() -> Vec<Resource> {
    let mut all = builtin_redirect_resources();
    all.extend(scriptlets::text_redirect_resources());
    all.extend(scriptlets::scriptlet_resources());
    all
}

fn builtin_redirect_resources() -> Vec<Resource> {
    let mk = |name: &str, aliases: &[&str], mime: MimeType, content: String| Resource {
        name: name.to_string(),
        aliases: aliases.iter().map(|a| a.to_string()).collect(),
        kind: ResourceType::Mime(mime),
        content,
        dependencies: vec![],
        permission: PermissionMask::default(),
    };
    vec![
        mk(
            "noop.js",
            &["noopjs", "abp-resource:blank-js"],
            MimeType::ApplicationJavascript,
            b64(b"(function() {\n    'use strict';\n})();\n"),
        ),
        mk("noop.txt", &["nooptext"], MimeType::TextPlain, b64(b"")),
        mk("empty", &[], MimeType::TextPlain, b64(b"")),
        mk(
            "noop.html",
            &["noopframe"],
            MimeType::TextHtml,
            b64(b"<!DOCTYPE html>\n<html><head><title></title></head><body></body></html>\n"),
        ),
        mk("noop.css", &["noopcss"], MimeType::TextCss, b64(b"")),
        mk("noop.json", &["noopjson"], MimeType::ApplicationJson, b64(b"{}")),
        mk(
            "1x1.gif",
            &["1x1-transparent.gif", "abp-resource:1x1-transparent-gif"],
            MimeType::ImageGif,
            b64(GIF_1X1),
        ),
        mk(
            "2x2.png",
            &["2x2-transparent.png", "abp-resource:2x2-transparent-png"],
            MimeType::ImagePng,
            PNG_2X2.to_string(),
        ),
        mk(
            "3x2.png",
            &["3x2-transparent.png", "abp-resource:3x2-transparent-png"],
            MimeType::ImagePng,
            PNG_3X2.to_string(),
        ),
        mk(
            "32x32.png",
            &["32x32-transparent.png", "abp-resource:32x32-transparent-png"],
            MimeType::ImagePng,
            PNG_32X32.to_string(),
        ),
    ]
}

fn finish(mut engine: Engine) -> *mut VeyraShieldsEngine {
    engine.use_resources(redirect_resources());
    Box::into_raw(Box::new(VeyraShieldsEngine { engine }))
}

/// Compiles an engine from `count` filter lists (ABP/uBO syntax text).
/// Returns null on failure. Lists must already be preprocessed (`!#if`).
#[no_mangle]
pub unsafe extern "C" fn veyra_shields_engine_from_lists(
    lists: *const VeyraShieldsStr,
    count: usize,
) -> *mut VeyraShieldsEngine {
    catch_unwind(AssertUnwindSafe(|| {
        let mut set = FilterSet::new(false);
        if count > 0 {
            if lists.is_null() {
                return std::ptr::null_mut();
            }
            for s in slice::from_raw_parts(lists, count) {
                if s.data.is_null() || s.len == 0 {
                    continue;
                }
                // Invalid UTF-8 is replaced, never rejected (lists are data).
                let text = String::from_utf8_lossy(slice::from_raw_parts(s.data, s.len));
                set.add_filter_list(text.into_owned(), ParseOptions::default());
            }
        }
        finish(Engine::new_with_filter_set(set))
    }))
    .unwrap_or(std::ptr::null_mut())
}

/// Loads an engine serialized by `veyra_shields_engine_serialize` (same crate
/// version). Returns null if the data is corrupt or from another version.
#[no_mangle]
pub unsafe extern "C" fn veyra_shields_engine_deserialize(
    data: *const u8,
    len: usize,
) -> *mut VeyraShieldsEngine {
    catch_unwind(AssertUnwindSafe(|| {
        if data.is_null() || len == 0 {
            return std::ptr::null_mut();
        }
        let mut engine = Engine::default();
        match engine.deserialize(slice::from_raw_parts(data, len)) {
            Ok(()) => finish(engine),
            Err(_) => std::ptr::null_mut(),
        }
    }))
    .unwrap_or(std::ptr::null_mut())
}

/// Serializes the engine. Returns false (and an empty buffer) on failure.
#[no_mangle]
pub unsafe extern "C" fn veyra_shields_engine_serialize(
    engine: *const VeyraShieldsEngine,
    out: *mut VeyraShieldsBytes,
) -> bool {
    if out.is_null() {
        return false;
    }
    *out = VeyraShieldsBytes::EMPTY;
    if engine.is_null() {
        return false;
    }
    match catch_unwind(AssertUnwindSafe(|| (*engine).engine.serialize())) {
        Ok(bytes) => {
            *out = VeyraShieldsBytes::from_vec(bytes);
            true
        }
        Err(_) => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn veyra_shields_engine_free(engine: *mut VeyraShieldsEngine) {
    if !engine.is_null() {
        let _ = catch_unwind(AssertUnwindSafe(|| drop(Box::from_raw(engine))));
    }
}

#[no_mangle]
pub unsafe extern "C" fn veyra_shields_bytes_free(bytes: VeyraShieldsBytes) {
    if !bytes.data.is_null() {
        drop(Vec::from_raw_parts(bytes.data, bytes.len, bytes.cap));
    }
}

/// Checks one network request. `request_type` uses adblock names: "script",
/// "image", "stylesheet", "xhr", "sub_frame", "font", "media", "websocket",
/// "ping", "object", "other", ... If `redirect_out` is not null and the
/// request should be blocked with a redirect resource, it receives the
/// resource as a `data:<mime>;base64,...` URL and `redirect` is set.
#[no_mangle]
pub unsafe extern "C" fn veyra_shields_check(
    engine: *const VeyraShieldsEngine,
    url: VeyraShieldsStr,
    source_url: VeyraShieldsStr,
    request_type: VeyraShieldsStr,
    redirect_out: *mut VeyraShieldsBytes,
) -> VeyraShieldsMatch {
    if !redirect_out.is_null() {
        *redirect_out = VeyraShieldsBytes::EMPTY;
    }
    if engine.is_null() {
        return VeyraShieldsMatch::default();
    }
    catch_unwind(AssertUnwindSafe(|| {
        let (Some(url), Some(source), Some(rtype)) =
            (as_str(&url), as_str(&source_url), as_str(&request_type))
        else {
            return VeyraShieldsMatch::default();
        };
        let Ok(request) = Request::new(url, source, rtype, "get") else {
            return VeyraShieldsMatch::default();
        };
        let r = (*engine).engine.check_network_request(&request);
        let block = r.should_block();
        let mut m = VeyraShieldsMatch {
            valid: true,
            matched: r.filter.is_some(),
            block,
            exception: r.exception.is_some(),
            important: r.important,
            third_party: request.is_third_party,
            redirect: false,
        };
        if block && !redirect_out.is_null() {
            if let Some(redirect) = r.redirect {
                *redirect_out = VeyraShieldsBytes::from_vec(redirect.into_bytes());
                m.redirect = true;
            }
        }
        m
    }))
    .unwrap_or_default()
}

/// Cosmetic resources for a page/frame URL: `selectors_out` receives the
/// hostname-specific and generic (non class/id) hide selectors joined by
/// '\n' (exceptions already applied); `script_out` the scriptlet code (empty:
/// no scriptlet resources are loaded in v1). Returns `generichide`.
#[no_mangle]
pub unsafe extern "C" fn veyra_shields_cosmetic(
    engine: *const VeyraShieldsEngine,
    url: VeyraShieldsStr,
    selectors_out: *mut VeyraShieldsBytes,
    script_out: *mut VeyraShieldsBytes,
) -> bool {
    if !selectors_out.is_null() {
        *selectors_out = VeyraShieldsBytes::EMPTY;
    }
    if !script_out.is_null() {
        *script_out = VeyraShieldsBytes::EMPTY;
    }
    if engine.is_null() {
        return false;
    }
    catch_unwind(AssertUnwindSafe(|| {
        let Some(url) = as_str(&url) else {
            return false;
        };
        let res = (*engine).engine.url_cosmetic_resources(url);
        if !selectors_out.is_null() && !res.hide_selectors.is_empty() {
            let mut sel: Vec<&str> = res
                .hide_selectors
                .iter()
                .map(|s| s.as_str())
                .filter(|s| !s.contains('\n'))
                .collect();
            sel.sort_unstable();
            *selectors_out = VeyraShieldsBytes::from_vec(sel.join("\n").into_bytes());
        }
        if !script_out.is_null() && !res.injected_script.is_empty() {
            *script_out = VeyraShieldsBytes::from_vec(res.injected_script.into_bytes());
        }
        res.generichide
    }))
    .unwrap_or(false)
}

/// Version of this C ABI (bump on any signature change).
#[no_mangle]
pub extern "C" fn veyra_shields_abi_version() -> u32 {
    2
}

// ------------------------------------------------------------------ ABI v2

/// One filter list with the permissions its scriptlet rules get
/// (`VEYRA_SHIELDS_TRUSTED`: trusted scriptlets allowed).
#[repr(C)]
pub struct VeyraShieldsList {
    pub text: VeyraShieldsStr,
    pub permissions: u8,
}

/// Like `veyra_shields_engine_from_lists`, with per-list permissions.
#[no_mangle]
pub unsafe extern "C" fn veyra_shields_engine_from_lists2(
    lists: *const VeyraShieldsList,
    count: usize,
) -> *mut VeyraShieldsEngine {
    catch_unwind(AssertUnwindSafe(|| {
        let mut set = FilterSet::new(false);
        if count > 0 {
            if lists.is_null() {
                return std::ptr::null_mut();
            }
            for l in slice::from_raw_parts(lists, count) {
                if l.text.data.is_null() || l.text.len == 0 {
                    continue;
                }
                let text = String::from_utf8_lossy(slice::from_raw_parts(l.text.data, l.text.len));
                let opts = ParseOptions {
                    permissions: PermissionMask::from_bits(l.permissions),
                    ..ParseOptions::default()
                };
                set.add_filter_list(text.into_owned(), opts);
            }
        }
        finish(Engine::new_with_filter_set(set))
    }))
    .unwrap_or(std::ptr::null_mut())
}

/// `veyra_shields_check` plus `$removeparam`: when the request is not blocked
/// and a removeparam rule changed the URL, `rewritten_out` receives the new
/// URL and `*rewritten` is set.
#[no_mangle]
pub unsafe extern "C" fn veyra_shields_check2(
    engine: *const VeyraShieldsEngine,
    url: VeyraShieldsStr,
    source_url: VeyraShieldsStr,
    request_type: VeyraShieldsStr,
    redirect_out: *mut VeyraShieldsBytes,
    rewritten_out: *mut VeyraShieldsBytes,
) -> VeyraShieldsMatch {
    if !redirect_out.is_null() {
        *redirect_out = VeyraShieldsBytes::EMPTY;
    }
    if !rewritten_out.is_null() {
        *rewritten_out = VeyraShieldsBytes::EMPTY;
    }
    if engine.is_null() {
        return VeyraShieldsMatch::default();
    }
    catch_unwind(AssertUnwindSafe(|| {
        let (Some(url), Some(source), Some(rtype)) =
            (as_str(&url), as_str(&source_url), as_str(&request_type))
        else {
            return VeyraShieldsMatch::default();
        };
        let Ok(request) = Request::new(url, source, rtype, "get") else {
            return VeyraShieldsMatch::default();
        };
        let r = (*engine).engine.check_network_request(&request);
        let block = r.should_block();
        let mut m = VeyraShieldsMatch {
            valid: true,
            matched: r.filter.is_some(),
            block,
            exception: r.exception.is_some(),
            important: r.important,
            third_party: request.is_third_party,
            redirect: false,
        };
        if block {
            if !redirect_out.is_null() {
                if let Some(redirect) = r.redirect {
                    *redirect_out = VeyraShieldsBytes::from_vec(redirect.into_bytes());
                    m.redirect = true;
                }
            }
        } else if !rewritten_out.is_null() {
            if let Some(u) = r.rewritten_url {
                if u != url {
                    *rewritten_out = VeyraShieldsBytes::from_vec(u.into_bytes());
                }
            }
        }
        m
    }))
    .unwrap_or_default()
}

/// `$csp` directives to add to a document / sub_frame response (empty: none).
#[no_mangle]
pub unsafe extern "C" fn veyra_shields_csp(
    engine: *const VeyraShieldsEngine,
    url: VeyraShieldsStr,
    source_url: VeyraShieldsStr,
    request_type: VeyraShieldsStr,
    out: *mut VeyraShieldsBytes,
) -> bool {
    if out.is_null() {
        return false;
    }
    *out = VeyraShieldsBytes::EMPTY;
    if engine.is_null() {
        return false;
    }
    catch_unwind(AssertUnwindSafe(|| {
        let (Some(url), Some(source), Some(rtype)) =
            (as_str(&url), as_str(&source_url), as_str(&request_type))
        else {
            return false;
        };
        let Ok(request) = Request::new(url, source, rtype, "get") else {
            return false;
        };
        match (*engine).engine.get_csp_directives(&request) {
            Some(csp) if !csp.is_empty() => {
                *out = VeyraShieldsBytes::from_vec(csp.into_bytes());
                true
            }
            _ => false,
        }
    }))
    .unwrap_or(false)
}

fn json_str(s: &str) -> String {
    serde_json::to_string(s).unwrap_or_else(|_| "\"\"".to_string())
}

fn json_list<'a>(items: impl Iterator<Item = &'a String>) -> String {
    let mut v: Vec<&String> = items.collect();
    v.sort_unstable();
    let mut out = String::from("[");
    for (i, s) in v.iter().enumerate() {
        if i > 0 {
            out.push(',');
        }
        out.push_str(&json_str(s));
    }
    out.push(']');
    out
}

/// Cosmetic resources for a frame URL as JSON:
///   {"hide":[selectors], "procedural":[adblock procedural filter objects],
///    "exceptions":[class/id exceptions], "generichide":bool, "script":"..."}
#[no_mangle]
pub unsafe extern "C" fn veyra_shields_cosmetic_json(
    engine: *const VeyraShieldsEngine,
    url: VeyraShieldsStr,
    out: *mut VeyraShieldsBytes,
) -> bool {
    if out.is_null() {
        return false;
    }
    *out = VeyraShieldsBytes::EMPTY;
    if engine.is_null() {
        return false;
    }
    catch_unwind(AssertUnwindSafe(|| {
        let Some(url) = as_str(&url) else {
            return false;
        };
        let res = (*engine).engine.url_cosmetic_resources(url);
        let mut json = String::with_capacity(4096);
        json.push_str("{\"hide\":");
        json.push_str(&json_list(res.hide_selectors.iter()));
        json.push_str(",\"procedural\":[");
        let mut procedural: Vec<&String> = res.procedural_actions.iter().collect();
        procedural.sort_unstable();
        for (i, p) in procedural.iter().enumerate() {
            if i > 0 {
                json.push(',');
            }
            json.push_str(p); // Already JSON.
        }
        json.push_str("],\"exceptions\":");
        json.push_str(&json_list(res.exceptions.iter()));
        json.push_str(",\"generichide\":");
        json.push_str(if res.generichide { "true" } else { "false" });
        json.push_str(",\"script\":");
        json.push_str(&json_str(&res.injected_script));
        json.push('}');
        *out = VeyraShieldsBytes::from_vec(json.into_bytes());
        res.generichide
    }))
    .unwrap_or(false)
}

/// The scriptlet code for a frame URL (empty: none). Used in the renderer
/// with an engine compiled from the `+js` rules only.
#[no_mangle]
pub unsafe extern "C" fn veyra_shields_scriptlets(
    engine: *const VeyraShieldsEngine,
    url: VeyraShieldsStr,
    out: *mut VeyraShieldsBytes,
) -> bool {
    if out.is_null() {
        return false;
    }
    *out = VeyraShieldsBytes::EMPTY;
    if engine.is_null() {
        return false;
    }
    catch_unwind(AssertUnwindSafe(|| {
        let Some(url) = as_str(&url) else {
            return false;
        };
        let res = (*engine).engine.url_cosmetic_resources(url);
        if res.injected_script.is_empty() {
            return false;
        }
        *out = VeyraShieldsBytes::from_vec(res.injected_script.into_bytes());
        true
    }))
    .unwrap_or(false)
}

fn split_lines(s: &str) -> impl Iterator<Item = &str> {
    s.split('\n').map(str::trim).filter(|l| !l.is_empty())
}

/// Generic class/id hide rules (`##.ad`, `###banner`) that match the given
/// classes and ids (each '\n'-separated), minus `exceptions` ('\n'-separated,
/// from `veyra_shields_cosmetic_json`). `out` receives matching selectors
/// joined by '\n'.
#[no_mangle]
pub unsafe extern "C" fn veyra_shields_hidden_class_id(
    engine: *const VeyraShieldsEngine,
    classes: VeyraShieldsStr,
    ids: VeyraShieldsStr,
    exceptions: VeyraShieldsStr,
    out: *mut VeyraShieldsBytes,
) -> bool {
    if out.is_null() {
        return false;
    }
    *out = VeyraShieldsBytes::EMPTY;
    if engine.is_null() {
        return false;
    }
    catch_unwind(AssertUnwindSafe(|| {
        let (Some(classes), Some(ids), Some(exceptions)) =
            (as_str(&classes), as_str(&ids), as_str(&exceptions))
        else {
            return false;
        };
        let exceptions: std::collections::HashSet<String> =
            split_lines(exceptions).map(str::to_string).collect();
        let sel = (*engine).engine.hidden_class_id_selectors(
            split_lines(classes),
            split_lines(ids),
            &exceptions,
        );
        if sel.is_empty() {
            return false;
        }
        *out = VeyraShieldsBytes::from_vec(sel.join("\n").into_bytes());
        true
    }))
    .unwrap_or(false)
}

/// Kinds returned by `veyra_shields_validate_rule`.
pub const RULE_INVALID: i32 = 0;
pub const RULE_SKIP: i32 = 1; // Comment or empty line.
pub const RULE_NETWORK: i32 = 2;
pub const RULE_COSMETIC_SITE: i32 = 3; // Hide rule for named sites.
pub const RULE_COSMETIC_GENERIC: i32 = 4; // Hide rule for every site.
pub const RULE_SCRIPTLET: i32 = 5;
pub const RULE_PROCEDURAL: i32 = 6; // Procedural or action (:style, :remove) rule.
pub const RULE_EXCEPTION: i32 = 7; // Cosmetic exception (#@#).

/// Checks one filter line (custom rules editor, element picker). Returns one
/// of the RULE_* kinds; for RULE_INVALID `error_out` receives the reason.
#[no_mangle]
pub unsafe extern "C" fn veyra_shields_validate_rule(
    line: VeyraShieldsStr,
    error_out: *mut VeyraShieldsBytes,
) -> i32 {
    if !error_out.is_null() {
        *error_out = VeyraShieldsBytes::EMPTY;
    }
    let set_error = |msg: String| {
        if !error_out.is_null() {
            *error_out = VeyraShieldsBytes::from_vec(msg.into_bytes());
        }
    };
    catch_unwind(AssertUnwindSafe(|| {
        let Some(line) = as_str(&line) else {
            set_error("not UTF-8".to_string());
            return RULE_INVALID;
        };
        let t = line.trim();
        if t.is_empty() || t.starts_with('!') || (t.starts_with('[') && t.ends_with(']')) {
            return RULE_SKIP;
        }
        if t.starts_with("#") && !t.starts_with("##") && !t.starts_with("#@#") && !t.starts_with("#?#") && !t.starts_with("#$#") {
            return RULE_SKIP; // "# comment"
        }
        use adblock::lists::{parse_filter, FilterParseError, ParsedLine};
        match parse_filter(t, false, ParseOptions::default()) {
            Ok(ParsedLine::Network(_)) => RULE_NETWORK,
            Ok(ParsedLine::Cosmetic(c)) => {
                use adblock::filters::cosmetic::CosmeticFilterMask;
                if c.mask.contains(CosmeticFilterMask::UNHIDE) {
                    RULE_EXCEPTION
                } else if c.mask.contains(CosmeticFilterMask::SCRIPT_INJECT) {
                    RULE_SCRIPTLET
                } else if c.action.is_some() || c.plain_css_selector().is_none() {
                    RULE_PROCEDURAL
                } else if c.has_hostname_constraint() || c.entities.is_some() {
                    RULE_COSMETIC_SITE
                } else {
                    RULE_COSMETIC_GENERIC
                }
            }
            Err(FilterParseError::Empty) => RULE_SKIP,
            Err(e) => {
                set_error(e.to_string());
                RULE_INVALID
            }
        }
    }))
    .unwrap_or_else(|_| {
        set_error("internal error".to_string());
        RULE_INVALID
    })
}

/// Static texts embedded in the crate (no free): 0 = content agent JS,
/// 1 = element picker JS. Empty for an unknown id.
#[no_mangle]
pub extern "C" fn veyra_shields_static_text(id: u32) -> VeyraShieldsStr {
    let s: &'static str = match id {
        0 => include_str!("../js/agent.js"),
        1 => include_str!("../js/picker.js"),
        _ => "",
    };
    VeyraShieldsStr {
        data: s.as_ptr(),
        len: s.len(),
    }
}

#[cfg(test)]
mod tests;
