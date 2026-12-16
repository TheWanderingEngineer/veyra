#include "app/core/alloy_menu.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <utility>

namespace veyra::alloy_menu {
namespace {

using Kind = Item::Kind;

Item Cmd(int id, std::string label, bool enabled = true) {
  Item item;
  item.id = id;
  item.label = std::move(label);
  item.enabled = enabled;
  return item;
}

Item Check(int id, std::string label, bool checked) {
  Item item = Cmd(id, std::move(label));
  item.kind = Kind::kCheck;
  item.checked = checked;
  return item;
}

Item Separator() {
  Item item;
  item.kind = Kind::kSeparator;
  return item;
}

Item SubMenu(int id, std::string label, std::vector<Item> items) {
  Item item;
  item.kind = Kind::kSubMenu;
  item.id = id;
  item.label = std::move(label);
  item.items = std::move(items);
  return item;
}

// Text shown as is ("&" is a mnemonic marker in menu labels).
std::string Escape(const std::string& text) {
  std::string out;
  out.reserve(text.size());
  for (char c : text) {
    if (c == '&') out.push_back('&');
    out.push_back(c);
  }
  return out;
}

// Drops leading, trailing and doubled separators.
void Tidy(std::vector<Item>* items) {
  std::vector<Item> out;
  for (Item& item : *items) {
    if (item.kind == Kind::kSeparator && (out.empty() || out.back().kind == Kind::kSeparator)) continue;
    out.push_back(std::move(item));
  }
  while (!out.empty() && out.back().kind == Kind::kSeparator) out.pop_back();
  *items = std::move(out);
}

std::vector<Item> ProfileItems(const std::vector<page_basics::ProfileChoice>& profiles) {
  std::vector<Item> items;
  const size_t n = std::min<size_t>(
      profiles.size(), page_basics::kCmdOpenLinkInProfileLast - page_basics::kCmdOpenLinkInProfileFirst + 1);
  for (size_t k = 0; k < n; ++k) {
    items.push_back(Cmd(page_basics::kCmdOpenLinkInProfileFirst + static_cast<int>(k), Escape(profiles[k].name)));
  }
  return items;
}

std::vector<Item> FeatureItems(const std::vector<std::string>& labels) {
  std::vector<Item> items;
  const size_t n = std::min<size_t>(labels.size(),
                                    page_basics::kCmdFeatureMenuLast - page_basics::kCmdFeatureMenuFirst + 1);
  for (size_t k = 0; k < n; ++k) {
    items.push_back(Cmd(page_basics::kCmdFeatureMenuFirst + static_cast<int>(k), Escape(labels[k])));
  }
  return items;
}

void AddPlainFeatureItems(const std::vector<std::string>& labels, std::vector<Item>* m) {
  const size_t n = std::min<size_t>(labels.size(),
                                    page_basics::kCmdFeatureItemLast - page_basics::kCmdFeatureItemFirst + 1);
  for (size_t k = 0; k < n; ++k) {
    m->push_back(Cmd(page_basics::kCmdFeatureItemFirst + static_cast<int>(k), Escape(labels[k])));
  }
}

}  // namespace

bool Build(const Input& in, std::vector<Item>* out) {
  out->clear();
  if (in.editable) return false;
  std::vector<Item>& m = *out;
  const bool has_feature_menu = !in.feature_menu_label.empty() && !in.feature_menu_items.empty();

  // Links.
  const bool link = !in.link_url.empty();
  const bool link_openable = link && page_basics::IsOpenableLinkUrl(in.link_url);
  if (link_openable) {
    m.push_back(Cmd(kOpenLinkInNewTab, "Open Link in New &Tab"));
    if (in.link_split) m.push_back(Cmd(page_basics::kCmdOpenLinkInSplit, "Open Link in &Split View"));  // WS-001.
    m.push_back(Cmd(kOpenLinkInNewWindow, "Open Link in New &Window"));
    // A private window's links stay private anyway (INC-001).
    if (!in.is_private) m.push_back(Cmd(kOpenLinkInPrivateWindow, "Open Link in &Private Window"));
    if (!in.profiles.empty()) {
      m.push_back(SubMenu(page_basics::kCmdOpenLinkInProfile, "Open Link in P&rofile", ProfileItems(in.profiles)));
    }
    AddPlainFeatureItems(in.feature_items, &m);
    if (has_feature_menu) {
      m.push_back(SubMenu(page_basics::kCmdFeatureMenu, Escape(in.feature_menu_label),
                          FeatureItems(in.feature_menu_items)));
    }
    m.push_back(Separator());
    m.push_back(Cmd(kSaveLinkAs, "Save Lin&k As\xE2\x80\xA6"));
  }
  if (link) {
    m.push_back(Cmd(kCopyLinkAddress, "Copy Link A&ddress"));
    m.push_back(Separator());
  }

  // Images, videos and audio, in Chrome's order (macOS words). Open, save
  // and copy the address only with a source that can be opened (http, https,
  // file; streams such as YouTube's blob: sources have none).
  const size_t media_start = m.size();
  if (in.media != Media::kNone) {
    const bool openable = page_basics::IsOpenableLinkUrl(in.media_url);
    const char* noun = in.media == Media::kImage ? "Image" : in.media == Media::kVideo ? "Video" : "Audio";
    if (in.media != Media::kImage && !in.media_state.in_error) {
      const MediaState& s = in.media_state;
      if (s.can_loop) m.push_back(Check(kMediaLoop, "Loop", s.loop));
      if (s.can_toggle_controls) m.push_back(Check(kMediaShowControls, "Show Controls", s.controls));
      if (in.media == Media::kVideo && s.can_picture_in_picture) {
        m.push_back(Check(kMediaPictureInPicture, "Picture in Picture", s.picture_in_picture));
      }
      m.push_back(Separator());
    }
    if (openable) {
      m.push_back(Cmd(kOpenMediaInNewTab, std::string("Open ") + noun + " in New Tab"));
      m.push_back(Cmd(kSaveMediaAs, std::string("Save ") + noun + " As\xE2\x80\xA6"));
    }
    if (in.media == Media::kImage && in.image_copyable) m.push_back(Cmd(kCopyImage, "Copy Image"));
    if (openable) m.push_back(Cmd(kCopyMediaAddress, std::string("Copy ") + noun + " Address"));
    m.push_back(Separator());
  }
  const bool media = std::any_of(m.begin() + static_cast<std::ptrdiff_t>(media_start), m.end(),
                                 [](const Item& item) { return item.kind != Kind::kSeparator; });

  // Selected text.
  const bool selection = in.selection.find_first_not_of(" \t\r\n\f\v") != std::string::npos;
  if (selection) {
    m.push_back(Cmd(kCefCopy, "&Copy"));
    m.push_back(Cmd(page_basics::kCmdSearchSelection,
                        page_basics::SearchSelectionLabel(in.engine_name, in.selection)));
    // Features' selection items (TRN-006 "Translate “…”").
    for (size_t k = 0; k < in.selection_items.size(); ++k) {
      const int id = page_basics::kCmdFeatureExtraFirst + static_cast<int>(k);
      if (id > page_basics::kCmdFeatureExtraLast) break;
      m.push_back(Cmd(id, Escape(in.selection_items[k])));
    }
    m.push_back(Separator());
  }

  // The page itself (nothing more specific under the pointer, e.g. a video
  // in error with a blob: source).
  if (!link && !media && !selection) {
    m.push_back(Cmd(kCefBack, "&Back", in.can_go_back));
    m.push_back(Cmd(kCefForward, "&Forward", in.can_go_forward));
    m.push_back(Cmd(kCefReload, "&Reload"));
    m.push_back(Separator());
    m.push_back(Cmd(kCefPrint, "&Print\xE2\x80\xA6"));
    m.push_back(Separator());
    m.push_back(Cmd(page_basics::kCmdViewSource, "&View Page Source"));
    if (in.in_frame) m.push_back(Cmd(page_basics::kCmdViewFrameSource, "View &Frame Source"));
    if (in.page_had_dialog || in.dialogs_blocked) {
      m.push_back(Separator());
      m.push_back(in.dialogs_blocked ? Cmd(page_basics::kCmdAllowDialogs, "Allow dialogs from this page")
                                     : Cmd(page_basics::kCmdBlockDialogs, "Block dialogs from this page"));
    }
    // Features' page items (TRN-004 "Translate page"); no selection here, so they come first in
    // page_basics::FeatureExtraIndex order.
    if (!in.page_items.empty()) m.push_back(Separator());
    for (size_t k = 0; k < in.page_items.size(); ++k) {
      const int id = page_basics::kCmdFeatureExtraFirst + static_cast<int>(k);
      if (id > page_basics::kCmdFeatureExtraLast) break;
      m.push_back(Cmd(id, Escape(in.page_items[k])));
    }
    if (!in.feature_items.empty()) {
      m.push_back(Separator());
      AddPlainFeatureItems(in.feature_items, &m);
    }
    if (has_feature_menu) {
      if (in.feature_items.empty()) m.push_back(Separator());
      m.push_back(SubMenu(page_basics::kCmdFeatureMenu, Escape(in.feature_menu_label),
                          FeatureItems(in.feature_menu_items)));
    }
  }

  m.push_back(Separator());
  m.push_back(Cmd(kInspect, "I&nspect"));
  Tidy(out);
  return true;
}

bool IsCopyableImageUrl(const std::string& url) {
  if (page_basics::IsOpenableLinkUrl(url)) return true;
  std::string head = url.substr(0, 11);
  std::transform(head.begin(), head.end(), head.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return head.rfind("data:image/", 0) == 0 || (head.rfind("blob:", 0) == 0 && url.size() > 5);
}

MediaAction MediaActionFor(int command, const MediaState& state) {
  MediaAction action;
  action.command = command;
  switch (command) {
    case kMediaLoop: action.on = !state.loop; break;
    case kMediaShowControls: action.on = !state.controls; break;
    case kMediaPictureInPicture: action.on = !state.picture_in_picture; break;
    default: action.command = 0; break;
  }
  return action;
}

namespace {

// |s| as a JavaScript string literal.
std::string JsString(const std::string& s) {
  std::string out = "\"";
  for (size_t i = 0; i < s.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c == '"' || c == '\\') {
      out.push_back('\\');
      out.push_back(static_cast<char>(c));
    } else if (c < 0x20 || c == 0x7F) {
      char buf[8];
      std::snprintf(buf, sizeof(buf), "\\u%04x", c);
      out += buf;
    } else if (c == 0xE2 && i + 2 < s.size() && static_cast<unsigned char>(s[i + 1]) == 0x80 &&
               (static_cast<unsigned char>(s[i + 2]) == 0xA8 || static_cast<unsigned char>(s[i + 2]) == 0xA9)) {
      out += static_cast<unsigned char>(s[i + 2]) == 0xA8 ? "\\u2028" : "\\u2029";  // Line breaks in JS.
      i += 2;
    } else {
      out.push_back(static_cast<char>(c));
    }
  }
  return out + "\"";
}

std::string JsNumber(double v) {
  if (std::isnan(v) || std::isinf(v)) return "NaN";
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.2f", v);
  return buf;
}

// The page side of MediaScript (see alloy_menu.h); ACT, ON, X, Y and SRC
// come first.
constexpr char kMediaScriptBody[] = R"JS(
const want=(e)=>e&&e.nodeType===1&&(e.localName==='video'||(act!=='pip'&&e.localName==='audio'));
const up=(e)=>{for(let n=e;n;n=n.parentNode||n.host)if(want(n))return n;return null;};
const seen=new Set();
const at=(root)=>{for(const e of root.elementsFromPoint(x,y)){const m=up(e);if(m)return m;
  if(e.shadowRoot&&!seen.has(e.shadowRoot)){seen.add(e.shadowRoot);const s=at(e.shadowRoot);if(s)return s;}}
  return null;};
const list=(root,out)=>{for(const e of root.querySelectorAll('*')){if(want(e))out.push(e);
  if(e.shadowRoot)list(e.shadowRoot,out);}return out;};
const area=(e)=>{const r=e.getBoundingClientRect();return r.width*r.height;};
let doc=document,el=null;
if(x===x&&y===y){
  for(let hop=0;hop<10;hop++){
    const top=doc.elementFromPoint(x,y);
    if(!top||!/^i?frame$/.test(top.localName)){el=at(doc);break;}
    let inner=null;try{inner=top.contentDocument;}catch(e){}
    if(!inner)return 'frame';
    const r=top.getBoundingClientRect(),cs=getComputedStyle(top);
    x-=r.left+top.clientLeft+parseFloat(cs.paddingLeft);
    y-=r.top+top.clientTop+parseFloat(cs.paddingTop);
    doc=inner;
  }
}
if(!el){
  const all=list(doc,[]);
  el=(src&&all.find((m)=>m.currentSrc===src||m.src===src))||null;
  if(!el){
    const playing=all.filter((m)=>!m.paused&&m.localName==='video').sort((a,b)=>area(b)-area(a));
    el=playing[0]||(all.length===1?all[0]:null);
  }
}
if(!el)return 'none';
if(act==='loop'){el.loop=on;return 'loop='+el.loop;}
if(act==='controls'){el.controls=on;return 'controls='+el.controls;}
if(act==='speed'){const s=[1,1.25,1.5,2,0.75];el.playbackRate=s[(s.indexOf(el.playbackRate)+1)%s.length];return 'speed='+el.playbackRate;}
if(act==='time')return 'time='+Math.floor(el.currentTime||0);
const d=el.ownerDocument;
if(!on)return d.pictureInPictureElement?d.exitPictureInPicture().then(()=>'pip=exit',(e)=>'pip-failed:'+e):'pip=exit';
return el.requestPictureInPicture().then(()=>'pip=enter',(e)=>'pip-failed:'+e);
})())JS";

}  // namespace

std::string MediaScript(const MediaAction& action, double css_x, double css_y, const std::string& source_url) {
  const char* act = action.command == kMediaLoop             ? "loop"
                    : action.command == kMediaShowControls   ? "controls"
                    : action.command == kMediaPictureInPicture ? "pip"
                                                               : "";
  return MediaScriptFor(act, action.on, css_x, css_y, source_url);
}

std::string MediaScriptFor(std::string_view act, bool on, double css_x, double css_y, const std::string& source_url) {
  return std::string("(()=>{const act='") + std::string(act) + "',on=" + (on ? "true" : "false") +
         ",src=" + JsString(source_url) + ";let x=" + JsNumber(css_x) + ",y=" + JsNumber(css_y) + ";" +
         kMediaScriptBody;
}

}  // namespace veyra::alloy_menu
