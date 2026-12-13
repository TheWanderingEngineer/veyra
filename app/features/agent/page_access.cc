#include "app/features/agent/page_access.h"

#include <map>
#include <memory>
#include <utility>

#include "app/core/devtools_call.h"
#include "app/features/agent/core/json_write.h"
#include "app/features/agent/agent_tool.h"
#include "app/features/agent/page_script.h"
#include "app/features/feature.h"
#include "app/services/crypto/crypto.h"
#include "include/cef_parser.h"

namespace veyra::agent {
namespace {

// The agent's isolated world per tab: the browser it belongs to and its execution context.
struct World {
  int browser_id = 0;
  int context_id = 0;
};
std::map<int, World>& Worlds() {
  static auto* worlds = new std::map<int, World>();
  return *worlds;
}

// A random marker set in each world the agent creates. A cached context id that no longer names the agent's
// world (the document changed; ids can be reused by a new renderer) fails the check instead of running the
// agent's code in the page's own world.
const std::string& WorldToken() {
  static const std::string token = [] {
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    for (unsigned char b : crypto::RandomBytes(16)) {
      out.push_back(kHex[b >> 4]);
      out.push_back(kHex[b & 15]);
    }
    return out;
  }();
  return token;
}

constexpr char kWrongWorld[] = "veyra-agent: world changed";

std::string GuardedExpression(const std::string& expression) {
  return "if (globalThis.__vaToken !== \"" + WorldToken() + "\") throw new Error(\"" + kWrongWorld + "\");\n" +
         kPageLib + "\n;" + expression;
}

CefRefPtr<CefDictionaryValue> Dict() { return CefDictionaryValue::Create(); }

// Runtime.evaluate in |context_id|; |done(value, error, context_gone)|.
void EvaluateIn(CefRefPtr<CefBrowser> browser, int context_id, const std::string& expression, int timeout_ms,
                std::function<void(CefRefPtr<CefValue>, std::string, bool)> done) {
  CefRefPtr<CefDictionaryValue> p = Dict();
  p->SetString("expression", expression);
  p->SetInt("contextId", context_id);
  p->SetBool("returnByValue", true);
  p->SetBool("awaitPromise", true);
  Cdp(browser, "Runtime.evaluate", p, timeout_ms, [done](CefRefPtr<CefDictionaryValue> r) {
    if (!r) return done(nullptr, "no answer from the page", true);
    if (r->GetType("exceptionDetails") == VTYPE_DICTIONARY) {
      CefRefPtr<CefDictionaryValue> ex = r->GetDictionary("exceptionDetails");
      std::string message = ex->GetString("text").ToString();
      if (ex->GetType("exception") == VTYPE_DICTIONARY) {
        CefRefPtr<CefDictionaryValue> e = ex->GetDictionary("exception");
        const std::string d = e->GetString("description").ToString();
        if (!d.empty()) message = d.substr(0, d.find('\n'));
      }
      const bool gone = message.find(kWrongWorld) != std::string::npos;
      // "Error: ..." -> "..."
      if (message.rfind("Error: ", 0) == 0) message = message.substr(7);
      return done(nullptr, message, gone);
    }
    CefRefPtr<CefValue> value;
    if (r->GetType("result") == VTYPE_DICTIONARY) {
      CefRefPtr<CefDictionaryValue> res = r->GetDictionary("result");
      // A copy: GetValue gives a reference into |r|, which dies when this callback returns; callers keep the value
      // across later CDP calls (get_page_info crashed on the Mac in 0.3.6 using a dead reference).
      if (res->HasKey("value")) {
        if (CefRefPtr<CefValue> ref = res->GetValue("value")) value = ref->Copy();
      }
    }
    done(value, {}, false);
  });
}

// Creates the agent's isolated world in the main frame, marks it, and remembers it.
void CreateWorld(CefRefPtr<CefBrowser> browser, int tab_id, int timeout_ms,
                 std::function<void(int context_id, std::string error)> done) {
  Cdp(browser, "Page.getFrameTree", Dict(), timeout_ms, [browser, tab_id, timeout_ms, done](
                                                            CefRefPtr<CefDictionaryValue> tree) {
    std::string frame_id;
    if (tree && tree->GetType("frameTree") == VTYPE_DICTIONARY) {
      CefRefPtr<CefDictionaryValue> ft = tree->GetDictionary("frameTree");
      if (ft->GetType("frame") == VTYPE_DICTIONARY) frame_id = ft->GetDictionary("frame")->GetString("id");
    }
    if (frame_id.empty()) return done(0, "the page did not answer (still loading, or not responding)");
    CefRefPtr<CefDictionaryValue> p = Dict();
    p->SetString("frameId", frame_id);
    p->SetString("worldName", "veyra-agent");
    p->SetBool("grantUniveralAccess", false);  // (sic: the protocol's spelling)
    Cdp(browser, "Page.createIsolatedWorld", p, timeout_ms,
        [browser, tab_id, timeout_ms, done](CefRefPtr<CefDictionaryValue> r) {
          const int id = r && r->GetType("executionContextId") == VTYPE_INT ? r->GetInt("executionContextId") : 0;
          if (!id) return done(0, "could not reach the page's content");
          EvaluateIn(browser, id, "globalThis.__vaToken = \"" + WorldToken() + "\"; true", timeout_ms,
                     [browser, tab_id, id, done](CefRefPtr<CefValue>, std::string error, bool) {
                       if (!error.empty()) return done(0, error);
                       Worlds()[tab_id] = World{browser->GetIdentifier(), id};
                       done(id, {});
                     });
        });
  });
}

void EvalAttempt(CefRefPtr<CefBrowser> browser, int tab_id, const std::string& expression, int timeout_ms,
                 EvalDone done, bool fresh) {
  auto run = [browser, tab_id, expression, timeout_ms, done, fresh](int context_id) {
    EvaluateIn(browser, context_id, GuardedExpression(expression), timeout_ms,
               [browser, tab_id, expression, timeout_ms, done, fresh](CefRefPtr<CefValue> value, std::string error,
                                                                      bool gone) {
                 if (gone && !fresh) {
                   // The document changed since the world was made: a new world (fresh refs), once.
                   Worlds().erase(tab_id);
                   return EvalAttempt(browser, tab_id, expression, timeout_ms, done, true);
                 }
                 if (gone && error.find(kWrongWorld) != std::string::npos) error = "the page changed; try again";
                 done(value, error);
               });
  };
  auto it = Worlds().find(tab_id);
  if (it != Worlds().end() && it->second.browser_id == browser->GetIdentifier()) return run(it->second.context_id);
  CreateWorld(browser, tab_id, timeout_ms, [run, done](int context_id, std::string error) {
    if (!context_id) return done(nullptr, error);
    run(context_id);
  });
}

void Input(CefRefPtr<CefBrowser> browser, const std::string& method, CefRefPtr<CefDictionaryValue> p,
           InputDone done) {
  Cdp(browser, method, p, 10000, [done](CefRefPtr<CefDictionaryValue> r) {
    if (done) done(r != nullptr);
  });
}

CefRefPtr<CefDictionaryValue> Mouse(const char* type, double x, double y) {
  CefRefPtr<CefDictionaryValue> p = Dict();
  p->SetString("type", type);
  p->SetDouble("x", x);
  p->SetDouble("y", y);
  p->SetString("pointerType", "mouse");
  return p;
}

}  // namespace

void Cdp(CefRefPtr<CefBrowser> browser, const std::string& method, CefRefPtr<CefDictionaryValue> params,
         int timeout_ms, CdpDone done) {
  auto fired = std::make_shared<bool>(false);
  auto shared_done = std::make_shared<CdpDone>(std::move(done));
  if (!browser) {
    PostToUi([shared_done]() { (*shared_done)(nullptr); });
    return;
  }
  devtools::Call(browser, method, params ? params : Dict(), [fired, shared_done](CefRefPtr<CefDictionaryValue> r) {
    if (*fired) return;
    *fired = true;
    (*shared_done)(r);
  });
  PostDelayed(
      [fired, shared_done]() {
        if (*fired) return;
        *fired = true;
        (*shared_done)(nullptr);
      },
      timeout_ms);
}

void EvalInPage(CefRefPtr<CefBrowser> browser, int tab_id, const std::string& expression, int timeout_ms,
                EvalDone done) {
  if (!browser) {
    PostToUi([done]() { done(nullptr, "the tab has no page loaded"); });
    return;
  }
  EvalAttempt(browser, tab_id, expression, timeout_ms, std::move(done), /*fresh=*/false);
}

void ForgetPage(int tab_id) { Worlds().erase(tab_id); }

void SelectionOf(CefRefPtr<CefBrowser> browser, int tab_id, size_t max_bytes,
                 std::function<void(std::string text, std::string error)> done) {
  // Text selected in a text field is not part of getSelection(); a protected field's selection is never read.
  static const char kExpr[] = R"JS((() => {
  let a = document.activeElement;
  while (a && a.shadowRoot && a.shadowRoot.activeElement) a = a.shadowRoot.activeElement;
  if (a && (a.tagName === 'TEXTAREA' || a.tagName === 'INPUT') && typeof a.selectionStart === 'number' &&
      a.selectionEnd > a.selectionStart) {
    const t = (a.getAttribute('type') || '').toLowerCase(), ac = (a.getAttribute('autocomplete') || '').toLowerCase();
    if (t === 'password' || /password|cc-|one-time-code/.test(ac)) return '';
    return a.value.substring(a.selectionStart, a.selectionEnd);
  }
  return String(getSelection() || '');
})())JS";
  EvalInPage(browser, tab_id, kExpr, 10000, [max_bytes, done](CefRefPtr<CefValue> v, std::string error) {
    if (!error.empty()) return done({}, error);
    std::string text = v && v->GetType() == VTYPE_STRING ? v->GetString().ToString() : std::string();
    json::TruncateUtf8(&text, max_bytes);
    done(std::move(text), {});
  });
}

void MouseClick(CefRefPtr<CefBrowser> browser, double x, double y, int click_count, InputDone done) {
  Input(browser, "Input.dispatchMouseEvent", Mouse("mouseMoved", x, y), [browser, x, y, click_count, done](bool ok) {
    if (!ok) return done(false);
    auto press = [browser, x, y](int count, std::function<void(bool)> next) {
      CefRefPtr<CefDictionaryValue> down = Mouse("mousePressed", x, y);
      down->SetString("button", "left");
      down->SetInt("buttons", 1);
      down->SetInt("clickCount", count);
      Input(browser, "Input.dispatchMouseEvent", down, [browser, x, y, count, next](bool ok2) {
        if (!ok2) return next(false);
        CefRefPtr<CefDictionaryValue> up = Mouse("mouseReleased", x, y);
        up->SetString("button", "left");
        up->SetInt("buttons", 0);
        up->SetInt("clickCount", count);
        Input(browser, "Input.dispatchMouseEvent", up, next);
      });
    };
    if (click_count >= 2) {
      press(1, [press, done](bool ok2) {
        if (!ok2) return done(false);
        press(2, done);
      });
    } else {
      press(1, done);
    }
  });
}

void MouseMove(CefRefPtr<CefBrowser> browser, double x, double y, InputDone done) {
  Input(browser, "Input.dispatchMouseEvent", Mouse("mouseMoved", x, y), std::move(done));
}

void MouseWheel(CefRefPtr<CefBrowser> browser, double x, double y, double dx, double dy, InputDone done) {
  CefRefPtr<CefDictionaryValue> p = Mouse("mouseWheel", x, y);
  p->SetDouble("deltaX", dx);
  p->SetDouble("deltaY", dy);
  Input(browser, "Input.dispatchMouseEvent", p, std::move(done));
}

void InsertText(CefRefPtr<CefBrowser> browser, const std::string& text, InputDone done) {
  CefRefPtr<CefDictionaryValue> p = Dict();
  p->SetString("text", text);
  Input(browser, "Input.insertText", p, std::move(done));
}

void PressKey(CefRefPtr<CefBrowser> browser, const KeySpec& key, InputDone done) {
  CefRefPtr<CefDictionaryValue> down = Dict();
  down->SetString("type", key.text.empty() ? "rawKeyDown" : "keyDown");
  down->SetString("key", key.key);
  down->SetString("code", key.code);
  down->SetInt("windowsVirtualKeyCode", key.key_code);
  down->SetInt("nativeVirtualKeyCode", key.key_code);
  down->SetInt("modifiers", key.modifiers);
  if (!key.text.empty()) {
    down->SetString("text", key.text);
    down->SetString("unmodifiedText", key.text);
  }
  Input(browser, "Input.dispatchKeyEvent", down, [browser, key, done](bool ok) {
    CefRefPtr<CefDictionaryValue> up = Dict();
    up->SetString("type", "keyUp");
    up->SetString("key", key.key);
    up->SetString("code", key.code);
    up->SetInt("windowsVirtualKeyCode", key.key_code);
    up->SetInt("nativeVirtualKeyCode", key.key_code);
    up->SetInt("modifiers", key.modifiers);
    Input(browser, "Input.dispatchKeyEvent", up, [ok, done](bool ok2) { done(ok && ok2); });
  });
}

}  // namespace veyra::agent
