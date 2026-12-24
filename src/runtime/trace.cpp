#include "runtime/trace.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <unordered_map>
#include <vector>

#include "runtime/output.h"
#include "runtime/tables.h"
#include "runtime_error.h"

namespace loonie::runtime {
namespace {

// A call inside a function, whose file is the one that `loc` is in.
RuntimeError::Entry entry(int function, Loc loc) {
  static std::unordered_map<int64_t, std::shared_ptr<const Source>> sources;
  const FunctionRecord& record = loonie_functions[function];
  auto& source = sources[record.source];
  if (!source) {
    const SourceRecord& file = loonie_sources[record.source];
    source = std::make_shared<const Source>(
        Source{file.name, {file.text, static_cast<size_t>(file.length)}});
  }
  return {record.name, source, loc};
}

// Turns one return address into trace entries. There can be several: the function
// itself, and the functions that the compiler has inlined there, innermost first.
void expand(const CallSite& site, std::vector<RuntimeError::Entry>& out) {
  Loc loc{site.line, site.column, site.length};
  for (int at = site.inlinedAt; at >= 0; at = loonie_inline_sites[at].parent) {
    const InlineSite& inlined = loonie_inline_sites[at];
    out.push_back(entry(inlined.callee, loc));
    loc = {inlined.line, inlined.column, inlined.length};
  }
  out.push_back(entry(site.function, loc));
}

[[noreturn]] void stop(const std::string& message, const std::vector<const CallSite*>& calls) {
  // A deep recursion has millions of calls, so expand only what gets printed.
  constexpr size_t kEnds = RuntimeError::kEnds;
  std::vector<RuntimeError::Entry> trace;
  size_t hidden = 0;
  if (calls.size() <= 2 * kEnds) {
    for (const CallSite* site : calls) expand(*site, trace);
  } else {
    std::vector<RuntimeError::Entry> top, bottom, one;
    size_t total = 0;
    for (const CallSite* site : calls) {
      one.clear();
      expand(*site, one);
      total += one.size();
      if (top.size() < kEnds) top.insert(top.end(), one.begin(), one.end());
    }
    for (size_t i = calls.size() - kEnds; i < calls.size(); ++i) expand(*calls[i], bottom);
    top.erase(top.begin() + kEnds, top.end());
    trace = std::move(top);
    trace.insert(trace.end(), bottom.end() - kEnds, bottom.end());
    hidden = total - 2 * kEnds;
  }
  flush();
  std::fputs(RuntimeError(message, std::move(trace), hidden).format().c_str(), stderr);
  std::_Exit(70);
}

}  // namespace

const CallSite* findSite(uintptr_t returnAddress) {
  static const auto sites = [] {
    std::unordered_map<uint32_t, const CallSite*> map;
    for (int64_t i = 0; i < loonie_call_site_count; ++i) {
      map[loonie_call_sites[i].returnOffset] = &loonie_call_sites[i];
    }
    return map;
  }();
  uintptr_t offset = returnAddress - reinterpret_cast<uintptr_t>(loonie_text);
  if (offset > UINT32_MAX) return nullptr;
  auto found = sites.find(static_cast<uint32_t>(offset));
  return found == sites.end() ? nullptr : found->second;
}

void fail(const std::string& message, const void* frame) { fail(message, frame, 0); }

void fail(const std::string& message, const void* frame, uintptr_t returnAddress) {
  std::vector<const CallSite*> calls;
  if (const CallSite* site = findSite(returnAddress)) calls.push_back(site);
  forEachCall(frame, [&](const CallSite& site, const char*) { calls.push_back(&site); });
  stop(message, calls);
}

}  // namespace loonie::runtime
