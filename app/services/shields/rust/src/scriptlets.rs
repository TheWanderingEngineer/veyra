// Veyra's scriptlet library and redirect resources (SHLD-006), read from the
// JavaScript files in ../js at compile time (include_str!). The file formats
// are described at the top of js/scriptlets.js and js/redirects.js.

use adblock::resources::{MimeType, PermissionMask, Resource, ResourceType};

use crate::b64;

/// Permission bit for "trusted" scriptlets. Lists Veyra trusts (the uBlock
/// Origin lists) are parsed with this bit; user rules never get it.
pub const TRUSTED: u8 = 0b0000_0001;

const SCRIPTLET_FILES: [&str; 3] = [
    include_str!("../js/scriptlets.js"),
    include_str!("../js/scriptlets_page.js"),
    include_str!("../js/scriptlets_net.js"),
];
const REDIRECTS: &str = include_str!("../js/redirects.js");

/// One `// @resource` / `// @redirect` block of a library file.
#[derive(Debug, Clone, PartialEq)]
pub struct Block<'a> {
    pub name: &'a str,
    pub aliases: Vec<&'a str>,
    pub deps: Vec<&'a str>,
    pub mime: Option<&'a str>,
    pub trusted: bool,
    pub body: String,
}

/// Splits `text` into blocks starting at lines `// @<marker> ...`. Text before
/// the first marker (the file header) is ignored. Trailing blank lines and
/// comment-only lines at the end of a block are dropped.
pub fn parse_blocks<'a>(text: &'a str, marker: &str) -> Vec<Block<'a>> {
    let prefix = format!("// @{marker} ");
    let mut blocks: Vec<Block<'a>> = Vec::new();
    let mut body: Vec<&'a str> = Vec::new();
    let finish = |blocks: &mut Vec<Block<'a>>, body: &mut Vec<&'a str>| {
        if let Some(last) = blocks.last_mut() {
            while let Some(line) = body.last() {
                let t = line.trim();
                if t.is_empty() || t.starts_with("//") {
                    body.pop();
                } else {
                    break;
                }
            }
            last.body = body.join("\n");
            last.body.push('\n');
        }
        body.clear();
    };
    for line in text.lines() {
        if let Some(rest) = line.strip_prefix(prefix.as_str()) {
            finish(&mut blocks, &mut body);
            let mut words = rest.split_whitespace();
            let Some(name) = words.next() else { continue };
            let mut block = Block {
                name,
                aliases: vec![],
                deps: vec![],
                mime: None,
                trusted: false,
                body: String::new(),
            };
            for w in words {
                if let Some(v) = w.strip_prefix("aliases=") {
                    block.aliases = v.split(',').filter(|s| !s.is_empty()).collect();
                } else if let Some(v) = w.strip_prefix("deps=") {
                    block.deps = v.split(',').filter(|s| !s.is_empty()).collect();
                } else if let Some(v) = w.strip_prefix("mime=") {
                    block.mime = Some(v);
                } else if w == "trusted" {
                    block.trusted = true;
                }
            }
            blocks.push(block);
        } else if !blocks.is_empty() {
            body.push(line);
        }
    }
    finish(&mut blocks, &mut body);
    blocks
}

fn mime(name: &str) -> MimeType {
    MimeType::from(name)
}

/// The scriptlet library as adblock resources.
pub fn scriptlet_resources() -> Vec<Resource> {
    let mut out = Vec::new();
    for file in SCRIPTLET_FILES {
        for b in parse_blocks(file, "resource") {
            let helper = b.name.ends_with(".fn");
            out.push(Resource {
                name: b.name.to_string(),
                aliases: b.aliases.iter().map(|s| s.to_string()).collect(),
                kind: ResourceType::Mime(if helper {
                    MimeType::FnJavascript
                } else {
                    MimeType::ApplicationJavascript
                }),
                content: b64(b.body.as_bytes()),
                dependencies: b.deps.iter().map(|s| s.to_string()).collect(),
                permission: if b.trusted {
                    PermissionMask::from_bits(TRUSTED)
                } else {
                    PermissionMask::default()
                },
            });
        }
    }
    out
}

/// The text redirect resources of js/redirects.js.
pub fn text_redirect_resources() -> Vec<Resource> {
    parse_blocks(REDIRECTS, "redirect")
        .into_iter()
        .map(|b| Resource {
            name: b.name.to_string(),
            aliases: b.aliases.iter().map(|s| s.to_string()).collect(),
            kind: ResourceType::Mime(mime(b.mime.unwrap_or("application/javascript"))),
            content: b64(b.body.as_bytes()),
            dependencies: vec![],
            permission: PermissionMask::default(),
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_blocks_and_attributes() {
        let text = "// header\n// @resource a.fn\nfunction a() {}\n\n// @resource b.js aliases=x.js,y.js deps=a.fn trusted\nfunction b() { a(); }\n// trailing comment\n";
        let blocks = parse_blocks(text, "resource");
        assert_eq!(blocks.len(), 2);
        assert_eq!(blocks[0].name, "a.fn");
        assert_eq!(blocks[0].body, "function a() {}\n");
        assert_eq!(blocks[1].aliases, vec!["x.js", "y.js"]);
        assert_eq!(blocks[1].deps, vec!["a.fn"]);
        assert!(blocks[1].trusted);
        assert_eq!(blocks[1].body, "function b() { a(); }\n");
    }

    #[test]
    fn every_scriptlet_is_one_named_function() {
        let mut names = std::collections::HashSet::new();
        for r in scriptlet_resources() {
            let text = String::from_utf8(
                base64::Engine::decode(&base64::engine::general_purpose::STANDARD, &r.content)
                    .unwrap(),
            )
            .unwrap();
            assert!(text.starts_with("function "), "{} must start with a function", r.name);
            assert!(names.insert(r.name.clone()), "duplicate {}", r.name);
            for a in &r.aliases {
                assert!(names.insert(a.clone()), "duplicate alias {a}");
            }
        }
        let all: Vec<Resource> = scriptlet_resources();
        for r in &all {
            for d in &r.dependencies {
                assert!(
                    all.iter().any(|x| &x.name == d && x.name.ends_with(".fn")),
                    "{} depends on unknown helper {d}",
                    r.name
                );
            }
        }
        assert!(names.contains("set.js") && names.contains("json-prune.js"));
    }

    #[test]
    fn redirect_resources_have_bodies() {
        let r = text_redirect_resources();
        assert!(r.iter().any(|x| x.name == "google-ima.js"));
        assert!(r.iter().all(|x| !x.content.is_empty()));
    }
}
