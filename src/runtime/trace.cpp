#include "runtime/trace.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>
#include <vector>

#include "runtime/output.h"
#include "runtime/tables.h"
#include "runtime_error.h"

namespace loonie::runtime {
namespace {

using SiteMap = std::unordered_map<uint32_t, const CallSite*>;

SiteMap mapSites() {
  SiteMap sites;
  for (int64_t i = 0; i < loonie_call_site_count; ++i) {
    sites[loonie_call_sites[i].returnOffset] = &loonie_call_sites[i];
  }
  return sites;
}

const CallSite* find(const SiteMap& sites, uintptr_t returnAddress) {
  uintptr_t offset = returnAddress - reinterpret_cast<uintptr_t>(loonie_text);
  if (offset > UINT32_MAX) return nullptr;
  auto found = sites.find(static_cast<uint32_t>(offset));
  return found == sites.end() ? nullptr : found->second;
}

// Every compiled function, and every function of this library, starts its frame with
// the caller's frame pointer and the return address.
struct FrameRecord {
  const FrameRecord* caller;
  uintptr_t returnAddress;
};

std::shared_ptr<const Source> source() {
  static auto source = std::make_shared<const Source>(Source{
      loonie_source_name, {loonie_source_text, static_cast<size_t>(loonie_source_length)}});
  return source;
}

// Turns one return address into trace entries. There can be several: the function
// itself, and the functions that the compiler has inlined there, innermost first.
void expand(const CallSite& site, std::vector<RuntimeError::Entry>& out) {
  Loc loc{site.line, site.column, site.length};
  for (int at = site.inlinedAt; at >= 0; at = loonie_inline_sites[at].parent) {
    const InlineSite& inlined = loonie_inline_sites[at];
    out.push_back({loonie_functions[inlined.callee], source(), loc});
    loc = {inlined.line, inlined.column, inlined.length};
  }
  out.push_back({loonie_functions[site.function], source(), loc});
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

void walk(const SiteMap& sites, const void* frame, std::vector<const CallSite*>& calls) {
  for (auto* record = static_cast<const FrameRecord*>(frame); record; record = record->caller) {
    const CallSite* site = find(sites, record->returnAddress);
    // Frames of this library come first, and at the end the one that started the program.
    if (site) calls.push_back(site);
    if (!site && !calls.empty()) break;
  }
}

}  // namespace

void fail(const std::string& message, const void* frame) {
  std::vector<const CallSite*> calls;
  walk(mapSites(), frame, calls);
  stop(message, calls);
}

void fail(const std::string& message, const void* frame, uintptr_t returnAddress) {
  SiteMap sites = mapSites();
  std::vector<const CallSite*> calls;
  if (const CallSite* site = find(sites, returnAddress)) calls.push_back(site);
  walk(sites, frame, calls);
  stop(message, calls);
}

}  // namespace loonie::runtime
