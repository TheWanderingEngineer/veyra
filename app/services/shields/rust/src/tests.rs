// Unit tests of the C ABI (cargo test). The C++ side has its own tests in
// tests/unit/shields_engine_test.cc.

use super::*;

fn s(text: &str) -> VeyraShieldsStr {
    VeyraShieldsStr {
        data: text.as_ptr(),
        len: text.len(),
    }
}

fn take(b: VeyraShieldsBytes) -> String {
    if b.data.is_null() {
        return String::new();
    }
    let v = unsafe { Vec::from_raw_parts(b.data, b.len, b.cap) };
    String::from_utf8(v).unwrap()
}

fn engine(lists: &[(&str, u8)]) -> *mut VeyraShieldsEngine {
    let l: Vec<VeyraShieldsList> = lists
        .iter()
        .map(|(t, p)| VeyraShieldsList {
            text: s(t),
            permissions: *p,
        })
        .collect();
    let e = unsafe { veyra_shields_engine_from_lists2(l.as_ptr(), l.len()) };
    assert!(!e.is_null());
    e
}

fn scriptlets(e: *mut VeyraShieldsEngine, url: &str) -> String {
    let mut out = VeyraShieldsBytes::EMPTY;
    unsafe { veyra_shields_scriptlets(e, s(url), &mut out) };
    take(out)
}

#[test]
fn scriptlet_rules_inject_veyra_functions() {
    let e = engine(&[(
        "example.com##+js(set, ytInitialPlayerResponse.adPlacements, undefined)\n\
         example.com##+js(json-prune, playerResponse.adPlacements)\n\
         other.org##+js(aopr, adblock)\n",
        0,
    )]);
    let script = scriptlets(e, "https://www.example.com/watch?v=1");
    assert!(script.contains("function setConstant("), "{script}");
    assert!(script.contains("function veyraSafe("));
    assert!(script.contains("function jsonPrune("));
    assert!(script.contains("setConstant(\"ytInitialPlayerResponse.adPlacements\", \"undefined\")"));
    assert!(!script.contains("abortOnPropertyRead("));
    assert_eq!(scriptlets(e, "https://unrelated.net/"), "");
    unsafe { veyra_shields_engine_free(e) };
}

#[test]
fn defuse_overlays_scriptlet() {
    // SEC-023: Veyra's own click-catcher scriptlet, by name and alias.
    let e = engine(&[(
        "video.example##+js(veyra-defuse-overlays)\nother.example##+js(defuse-overlays, .catcher)\n",
        0,
    )]);
    let script = scriptlets(e, "https://video.example/watch");
    assert!(script.contains("function veyraDefuseOverlays("), "{script}");
    assert!(script.contains("function veyraDomRun("));
    let other = scriptlets(e, "https://other.example/");
    assert!(other.contains("veyraDefuseOverlays(\".catcher\")"), "{other}");
    unsafe { veyra_shields_engine_free(e) };
}

#[test]
fn trusted_scriptlets_need_a_trusted_list() {
    let rule = "example.com##+js(trusted-set-cookie, a, b)\n";
    let untrusted = engine(&[(rule, 0)]);
    assert_eq!(scriptlets(untrusted, "https://example.com/"), "");
    let trusted = engine(&[(rule, scriptlets::TRUSTED)]);
    assert!(scriptlets(trusted, "https://example.com/").contains("trustedSetCookie("));
    unsafe {
        veyra_shields_engine_free(untrusted);
        veyra_shields_engine_free(trusted);
    }
}

#[test]
fn scriptlet_exceptions_apply() {
    let e = engine(&[(
        "example.com##+js(aopr, foo)\nsub.example.com#@#+js(aopr, foo)\n",
        0,
    )]);
    assert!(scriptlets(e, "https://example.com/").contains("abortOnPropertyRead("));
    assert_eq!(scriptlets(e, "https://sub.example.com/"), "");
    unsafe { veyra_shields_engine_free(e) };
}

#[test]
fn removeparam_rewrites_and_redirects_resolve() {
    let e = engine(&[(
        "||shop.test^$removeparam=ref_src\n\
         ||ads.test/ima3.js$script,redirect=google-ima.js\n\
         ||ads.test/gpt.js$script,redirect=googletagservices_gpt.js\n",
        0,
    )]);
    let mut redirect = VeyraShieldsBytes::EMPTY;
    let mut rewritten = VeyraShieldsBytes::EMPTY;
    let m = unsafe {
        veyra_shields_check2(
            e,
            s("https://shop.test/item?id=3&ref_src=feed"),
            s("https://shop.test/"),
            s("xhr"),
            &mut redirect,
            &mut rewritten,
        )
    };
    assert!(m.valid && !m.block);
    assert_eq!(take(rewritten), "https://shop.test/item?id=3");
    take(redirect);

    for (url, needle) in [
        ("https://ads.test/ima3.js", "google.ima"),
        ("https://ads.test/gpt.js", "googletag"),
    ] {
        let mut redirect = VeyraShieldsBytes::EMPTY;
        let mut rewritten = VeyraShieldsBytes::EMPTY;
        let m = unsafe {
            veyra_shields_check2(
                e,
                s(url),
                s("https://news.example/"),
                s("script"),
                &mut redirect,
                &mut rewritten,
            )
        };
        assert!(m.block && m.redirect, "{url}");
        let data = take(redirect);
        let b64 = data.split(',').nth(1).unwrap();
        let body = String::from_utf8(
            base64::engine::general_purpose::STANDARD.decode(b64).unwrap(),
        )
        .unwrap();
        assert!(body.contains(needle), "{url}: {body}");
        take(rewritten);
    }
    unsafe { veyra_shields_engine_free(e) };
}

#[test]
fn csp_directives() {
    let e = engine(&[("||csp.test^$csp=script-src 'self'\n", 0)]);
    let mut out = VeyraShieldsBytes::EMPTY;
    let ok = unsafe {
        veyra_shields_csp(
            e,
            s("https://csp.test/page"),
            s("https://csp.test/page"),
            s("main_frame"),
            &mut out,
        )
    };
    assert!(ok);
    assert_eq!(take(out), "script-src 'self'");
    unsafe { veyra_shields_engine_free(e) };
}

#[test]
fn cosmetic_json_and_generic_class_id() {
    let e = engine(&[(
        "##.ad-banner\n###sponsor\nexample.com##.site-ad\nexample.com##div:has-text(Sponsored)\n\
         example.com#@#.ad-banner\n",
        0,
    )]);
    let mut out = VeyraShieldsBytes::EMPTY;
    unsafe { veyra_shields_cosmetic_json(e, s("https://example.com/"), &mut out) };
    let json = take(out);
    let v: serde_json::Value = serde_json::from_str(&json).unwrap();
    assert!(v["hide"].as_array().unwrap().iter().any(|x| x == ".site-ad"), "{json}");
    let proc = v["procedural"].as_array().unwrap();
    assert_eq!(proc.len(), 1, "{json}");
    assert_eq!(proc[0]["selector"][1]["type"], "has-text");
    let exceptions: Vec<String> = v["exceptions"]
        .as_array()
        .unwrap()
        .iter()
        .map(|x| x.as_str().unwrap().to_string())
        .collect();
    assert_eq!(exceptions, vec![".ad-banner".to_string()]);

    let mut sel = VeyraShieldsBytes::EMPTY;
    unsafe {
        veyra_shields_hidden_class_id(
            e,
            s("ad-banner\nother"),
            s("sponsor"),
            s(&exceptions.join("\n")),
            &mut sel,
        )
    };
    let sel = take(sel);
    assert!(sel.contains("#sponsor"), "{sel}");
    assert!(!sel.contains(".ad-banner"), "{sel}");
    unsafe { veyra_shields_engine_free(e) };
}

fn validate(line: &str) -> (i32, String) {
    let mut err = VeyraShieldsBytes::EMPTY;
    let kind = unsafe { veyra_shields_validate_rule(s(line), &mut err) };
    (kind, take(err))
}

#[test]
fn validates_rules() {
    assert_eq!(validate("! comment").0, RULE_SKIP);
    assert_eq!(validate("").0, RULE_SKIP);
    assert_eq!(validate("||ads.example^$third-party").0, RULE_NETWORK);
    assert_eq!(validate("example.com##.ad").0, RULE_COSMETIC_SITE);
    assert_eq!(validate("##.ad").0, RULE_COSMETIC_GENERIC);
    assert_eq!(validate("example.com##+js(aopr, x)").0, RULE_SCRIPTLET);
    assert_eq!(validate("example.com##div:has-text(Ad)").0, RULE_PROCEDURAL);
    assert_eq!(validate("example.com##.x:style(color: red)").0, RULE_PROCEDURAL);
    assert_eq!(validate("example.com#@#.ad").0, RULE_EXCEPTION);
    let (kind, err) = validate("example.com##div[");
    assert_eq!(kind, RULE_INVALID);
    assert!(!err.is_empty());
    let (kind, err) = validate("##+js(aopr, x)");
    assert_eq!(kind, RULE_INVALID, "{err}");
}

#[test]
fn static_texts_are_embedded() {
    let agent = veyra_shields_static_text(0);
    let picker = veyra_shields_static_text(1);
    assert!(agent.len > 1000 && picker.len > 1000);
    assert_eq!(veyra_shields_static_text(9).len, 0);
}

/// Measurement (not run by default): `VEYRA_LISTS=<dir> cargo test --release -- --ignored --nocapture measure`.
#[test]
#[ignore]
fn measure_scriptlet_engine() {
    let dir = std::env::var("VEYRA_LISTS").expect("VEYRA_LISTS");
    let mut text = String::new();
    let mut all = String::new();
    for f in [
        "ubo-filters.txt",
        "ubo-privacy.txt",
        "ubo-quick-fixes.txt",
        "ubo-unbreak.txt",
        "easyprivacy.txt",
    ] {
        let t = std::fs::read_to_string(format!("{dir}/{f}")).unwrap();
        for l in t.lines() {
            if l.contains("#+js(") {
                text.push_str(l);
                text.push('\n');
            }
        }
        all.push_str(&t);
    }
    let start = std::time::Instant::now();
    let e = engine(&[(&text, scriptlets::TRUSTED)]);
    let compile = start.elapsed();
    let mut ser = VeyraShieldsBytes::EMPTY;
    unsafe { veyra_shields_engine_serialize(e, &mut ser) };
    let bytes = take_bytes(ser);
    let start = std::time::Instant::now();
    let e2 = unsafe { veyra_shields_engine_deserialize(bytes.as_ptr(), bytes.len()) };
    let load = start.elapsed();
    let start = std::time::Instant::now();
    let yt = scriptlets(e2, "https://www.youtube.com/watch?v=abc");
    let query = start.elapsed();
    println!(
        "scriptlet rules: {} bytes text, compile {:?}, serialized {} bytes, deserialize {:?}, youtube script {} bytes in {:?}",
        text.len(),
        compile,
        bytes.len(),
        load,
        yt.len(),
        query
    );
    let start = std::time::Instant::now();
    for _ in 0..100 {
        let _ = scriptlets(e2, "https://www.example-news.com/article/1");
    }
    println!("100 lookups (no match): {:?}", start.elapsed());
    let mut errors = std::collections::BTreeMap::new();
    for l in text.lines() {
        let (kind, err) = validate(l);
        if kind == RULE_INVALID {
            *errors.entry(err).or_insert(0) += 1;
        }
    }
    println!("invalid scriptlet lines: {errors:?}");
    // Which scriptlet names have no Veyra resource.
    let names: std::collections::HashSet<String> = scriptlets::scriptlet_resources()
        .into_iter()
        .flat_map(|r| std::iter::once(r.name).chain(r.aliases))
        .collect();
    let mut missing = std::collections::BTreeMap::new();
    for l in text.lines() {
        if let Some(i) = l.find("#+js(") {
            let inner = &l[i + 5..];
            let name = inner.split([',', ')']).next().unwrap_or("").trim();
            let canon = if name.ends_with(".js") { name.to_string() } else { format!("{name}.js") };
            if !name.is_empty() && !names.contains(&canon) {
                *missing.entry(canon).or_insert(0) += 1;
            }
        }
    }
    let mut v: Vec<_> = missing.into_iter().collect();
    v.sort_by(|a, b| b.1.cmp(&a.1));
    println!("scriptlets without a Veyra implementation (rules): {v:?}");
    let _ = all;
    unsafe {
        veyra_shields_engine_free(e);
        veyra_shields_engine_free(e2);
    }
}

fn take_bytes(b: VeyraShieldsBytes) -> Vec<u8> {
    if b.data.is_null() {
        return vec![];
    }
    unsafe { Vec::from_raw_parts(b.data, b.len, b.cap) }
}
