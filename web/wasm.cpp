// What the web page can call: explain a program, and run one.
//
// Strings go in as UTF-8 and come back as JSON that stays valid until the next
// call. While a program runs, its output goes to Module.onOutput in small pieces,
// so that the page can show the start of an endless loop.
#include <emscripten.h>

#include <array>
#include <memory>
#include <streambuf>
#include <string>

#include "explain.h"
#include "json.h"
#include "library.h"
#include "session.h"

using namespace loonie;

EM_JS(void, sendOutput, (const char* bytes, int length), {
  Module["onOutput"](HEAPU8.slice(bytes, bytes + length));
});

namespace {

class PageOutput : public std::streambuf {
 public:
  PageOutput() { setp(buffer_.data(), buffer_.data() + buffer_.size()); }

 private:
  int overflow(int c) override {
    sync();
    if (c != traits_type::eof()) sputc(static_cast<char>(c));
    return 0;
  }

  int sync() override {
    if (pptr() > pbase()) sendOutput(pbase(), static_cast<int>(pptr() - pbase()));
    setp(buffer_.data(), buffer_.data() + buffer_.size());
    return 0;
  }

  std::array<char, 1 << 12> buffer_;
};

const char* keep(const Json& json) {
  static std::string text;
  text = json.dump();
  return text.c_str();
}

}  // namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE const char* loonie_explain(const char* name, const char* text) {
  return keep(explain(Source{name, text}));
}

// `exitCode` is the one the command line would end with. `error` is the text of a
// compile or run-time error, or null.
EMSCRIPTEN_KEEPALIVE const char* loonie_run(const char* name, const char* text,
                                            int maxHeapMegabytes) {
  PageOutput buffer;
  std::ostream out(&buffer);
  Options options;
  options.heap.maxBytes = static_cast<size_t>(maxHeapMegabytes) << 20;
  Session session(options, out);
  Json error;
  int exitCode = 0;
  try {
    session.run(session.add(name, text));
  } catch (const CompileError& e) {
    error = format(e, session.program().sources);
    exitCode = 65;
  } catch (const RuntimeError& e) {
    error = e.format();
    exitCode = 70;
  } catch (const ProgramExit& exit) {
    exitCode = exit.code;
  }
  out.flush();
  const Heap::Stats& heap = session.heapStats();
  return keep(Json::Object{{"exitCode", exitCode},
                           {"error", std::move(error)},
                           {"collections", heap.collections},
                           {"objectsFreed", heap.objectsFreed},
                           {"peakBytes", heap.peakBytes}});
}

}
