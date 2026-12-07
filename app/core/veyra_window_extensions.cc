// The extension button's right-click menu (EXT-011): the window's part.
// Options and Manage open tabs; site access and removal go through
// Chromium's own extension management (app/core/extension_agent.h).
//
// macOS: no extensions (Alloy-style tabs, KNOWN_GAPS #14): the commands
// answer 409.
//
// Covers: EXT-011

#include "app/core/veyra_window.h"

#include <algorithm>

#include "app/core/extension_agent.h"
#include "app/core/extension_popup.h"
#include "include/base/cef_callback.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

bool IsExtensionId(const std::string& id) {
  return id.size() == 32 && std::all_of(id.begin(), id.end(), [](char c) { return c >= 'a' && c <= 'p'; });
}

std::string Quote(const std::string& s) {
  CefRefPtr<CefValue> v = CefValue::Create();
  v->SetString(s);
  return CefWriteJSON(v, JSON_WRITER_DEFAULT).ToString();
}

std::string ToJson(CefRefPtr<CefDictionaryValue> dict) {
  CefRefPtr<CefValue> v = CefValue::Create();
  v->SetDictionary(dict);
  return CefWriteJSON(v, JSON_WRITER_DEFAULT).ToString();
}

// "https://host/*" for an http(s) page, else empty (no per-site choice).
std::string SitePattern(const std::string& url, std::string* host) {
  CefURLParts parts;
  if (!CefParseURL(url, parts)) return {};
  const std::string scheme = CefString(&parts.scheme).ToString();
  const std::string h = CefString(&parts.host).ToString();
  if ((scheme != "http" && scheme != "https") || h.empty()) return {};
  if (host) *host = h;
  return scheme + "://" + h + "/*";
}

// The extension's host access, and whether it may run on |site|.
std::string SiteAccessJs(const std::string& id, const std::string& site) {
  return "(async()=>{const ID=" + Quote(id) + ",SITE=" + Quote(site) +
         ";const d=chrome.developerPrivate;const i=await d.getExtensionInfo(ID);"
         "const p=i.permissions&&i.permissions.runtimeHostPermissions;let canSite=false,onSite=false;"
         "if(p&&SITE){const m=(await d.getMatchingExtensionsForSite(SITE)).find(x=>x.id===ID);"
         "canSite=!!m;onSite=!!m&&m.siteAccess!=='ON_CLICK';}"
         "return{access:!p?'none':p.hostAccess==='ON_CLICK'?'click':p.hostAccess==='ON_ALL_SITES'?'all':'specific',"
         "canSite,onSite,canRemove:i.userMayModify!==false&&i.mustRemainInstalled!==true};})()";
}

std::string SetSiteAccessJs(const std::string& id, const std::string& access, const std::string& site) {
  std::string body;
  if (access == "click") {
    body = "await d.updateExtensionConfiguration({extensionId:ID,hostAccess:'ON_CLICK'});";
  } else if (access == "all") {
    body = "await d.updateExtensionConfiguration({extensionId:ID,hostAccess:'ON_ALL_SITES'});";
  } else {
    // This site only: from "all sites" first back to "on click" (Chromium's
    // own page does the same), then this site.
    body =
        "const i=await d.getExtensionInfo(ID);const p=i.permissions&&i.permissions.runtimeHostPermissions;"
        "if(p&&p.hostAccess==='ON_ALL_SITES')await d.updateExtensionConfiguration({extensionId:ID,"
        "hostAccess:'ON_CLICK'});await d.updateSiteAccess(SITE,[{id:ID,siteAccess:'ON_SPECIFIC_SITES'}]);";
  }
  return "(async()=>{const ID=" + Quote(id) + ",SITE=" + Quote(site) + ";const d=chrome.developerPrivate;" + body +
         "return true;})()";
}

// Chromium shows its own "Remove ...?" dialog; resolves after the choice.
std::string RemoveJs(const std::string& id) {
  return "(async()=>{const ID=" + Quote(id) +
         ";let err='';try{await chrome.management.uninstall(ID,{showConfirmDialog:true});}"
         "catch(e){err=String(e&&e.message||e);}"
         "const left=(await chrome.management.getAll()).some(x=>x.id===ID);"
         "return{removed:!left,error:left?err:''};})()";
}

}  // namespace

bool VeyraWindow::HandleExtensionMenuCommand(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                                             CefRefPtr<Callback> callback) {
  CEF_REQUIRE_UI_THREAD();
  const std::string id = args && args->GetType("id") == VTYPE_STRING ? args->GetString("id").ToString() : "";
  auto known = std::find_if(extensions_.begin(), extensions_.end(),
                            [&](const ExtensionInfo& e) { return e.id == id; });

  if (cmd == "extensions.manage") {
    // With a known id: that extension's details page.
    NewTab(known != extensions_.end() ? "chrome://extensions/?id=" + id : "chrome://extensions/",
           /*activate=*/true);
    callback->Success("{\"ok\":true}");
    return true;
  }
  if (is_private_) {
    callback->Failure(409, "extensions are off in private windows");
    return true;
  }
  if (!IsExtensionId(id) || known == extensions_.end()) {
    callback->Failure(404, "unknown extension");
    return true;
  }
  if (cmd == "extensions.options") {
    if (known->options_url.empty()) {
      callback->Failure(409, "extension has no options page");
      return true;
    }
    NewTab(known->options_url, /*activate=*/true);
    callback->Success("{\"ok\":true}");
    return true;
  }

  // Site access and removal: Chromium's extension management.
  if (!extension_agent_ && !closing_) {
    extension_agent_ = ExtensionAgent::Create(window_id_, tab_container_.get(), request_context_);
  }
  if (!extension_agent_ || closing_) {
    callback->Failure(409, "extension management is not available here");
    return true;
  }
  std::string host;
  std::string site;
  if (Tab* tab = ActiveTab(); tab && tab->browser) {
    site = SitePattern(tab->browser->GetMainFrame()->GetURL().ToString(), &host);
  }
  CefRefPtr<VeyraWindow> self(this);

  if (cmd == "extensions.siteAccess") {
    extension_agent_->Evaluate(SiteAccessJs(id, site), ExtensionAgent::kCallTimeoutMs,
                               [callback, host](CefRefPtr<CefValue> value, const std::string& error) {
                                 if (!value || value->GetType() != VTYPE_DICTIONARY) {
                                   callback->Failure(502, error.empty() ? "no answer" : error);
                                   return;
                                 }
                                 CefRefPtr<CefDictionaryValue> out = value->GetDictionary()->Copy(false);
                                 out->SetString("host", host);
                                 callback->Success(ToJson(out));
                               });
    return true;
  }
  if (cmd == "extensions.setSiteAccess") {
    const std::string access =
        args->GetType("access") == VTYPE_STRING ? args->GetString("access").ToString() : std::string();
    if (access != "click" && access != "site" && access != "all") {
      callback->Failure(400, "access must be click, site or all");
      return true;
    }
    if (access == "site" && site.empty()) {
      callback->Failure(409, "this page is not a website");
      return true;
    }
    extension_agent_->Evaluate(SetSiteAccessJs(id, access, site), ExtensionAgent::kCallTimeoutMs,
                               [callback](CefRefPtr<CefValue> value, const std::string& error) {
                                 if (!error.empty() || !value) {
                                   callback->Failure(502, error.empty() ? "no answer" : error);
                                   return;
                                 }
                                 callback->Success("{\"ok\":true}");
                               });
    return true;
  }
  if (cmd == "extensions.remove") {
    // Its popup goes first (it would show a page of a removed extension).
    ExtensionPopup::CloseForOpener(window_id_);
    extension_agent_->Evaluate(
        RemoveJs(id), ExtensionAgent::kRemoveTimeoutMs,
        [self, callback, id](CefRefPtr<CefValue> value, const std::string& error) {
          if (!value || value->GetType() != VTYPE_DICTIONARY) {
            callback->Failure(502, error.empty() ? "no answer" : error);
            return;
          }
          CefRefPtr<CefDictionaryValue> d = value->GetDictionary();
          const bool removed = d->GetType("removed") == VTYPE_BOOL && d->GetBool("removed");
          if (removed) self->OnExtensionRemoved(id);
          CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
          out->SetBool("removed", removed);
          callback->Success(ToJson(out));
        });
    return true;
  }
  return false;
}

void VeyraWindow::OnExtensionRemoved(const std::string& id) {
  // Gone from the row now; the profile file follows when Chromium writes it.
  removed_extensions_.insert(id);
  const size_t before = extensions_.size();
  std::erase_if(extensions_, [&](const ExtensionInfo& e) { return e.id == id; });
  if (extensions_.size() != before) PushExtensions();
  ScheduleExtensionRescan();
}

void VeyraWindow::OnExtensionAgentClosed() {
  if (closing_) {
    CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::RetryWindowClose, CefRefPtr<VeyraWindow>(this)));
  }
}

}  // namespace veyra
