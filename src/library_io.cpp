// The parts of the library that talk to the operating system.
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>

#include "library.h"

namespace loonie::io {
namespace {

std::string text(Value value) { return std::string(value.as<StringObject>()->view()); }

Value newString(Library& library, std::string_view text) {
  return Value::ofRef(library.heap.newString(text));
}

struct CloseFile {
  void operator()(std::FILE* file) const { std::fclose(file); }
};
using File = std::unique_ptr<std::FILE, CloseFile>;

// Every function that can fail calls this once, so an old error never stays.
void noteError(Library& library, bool failed) {
  library.error = failed ? std::strerror(errno ? errno : EIO) : "";
}

}  // namespace

Value error(Library& library, const Value*) { return newString(library, library.error); }

Value readFile(Library& library, const Value* args) {
  errno = 0;
  std::string contents;
  File file(std::fopen(text(args[0]).c_str(), "rb"));
  if (file) {
    char buffer[1 << 14];
    while (size_t size = std::fread(buffer, 1, sizeof buffer, file.get())) {
      contents.append(buffer, size);
    }
  }
  // Opening a folder works, and only reading it fails.
  bool failed = !file || std::ferror(file.get());
  noteError(library, failed);
  return newString(library, failed ? "" : contents);
}

Value writeFile(Library& library, const Value* args) {
  errno = 0;
  std::string_view contents = args[1].as<StringObject>()->view();
  File file(std::fopen(text(args[0]).c_str(), args[2].asBool() ? "ab" : "wb"));
  bool failed = !file || std::fwrite(contents.data(), 1, contents.size(), file.get()) !=
                             contents.size();
  // What is still in the buffer can fail to reach the disk.
  if (file && std::fflush(file.get()) != 0) failed = true;
  noteError(library, failed);
  return Value();
}

Value readLine(Library& library, const Value*) {
  library.flush();  // a question has to be on the screen before the answer
  std::string line;
  int c;  // not from std::cin, which would add the streams of C++ to every compiled program
  while ((c = std::getchar()) != EOF && c != '\n') line += static_cast<char>(c);
  bool isAtEnd = c == EOF && line.empty();
  library.error = isAtEnd ? "the input has ended" : "";
  return newString(library, line);
}

Value argument(Library& library, const Value* args) {
  auto number = static_cast<size_t>(args[0].asInt());
  bool exists = number < library.arguments.size();
  library.error = exists ? "" : "there is no such argument";
  return newString(library, exists ? library.arguments[number] : "");
}

Value write(Library& library, const Value* args) {
  library.write(args[0].as<StringObject>()->view());
  return Value();
}

Value exit(Library&, const Value* args) { throw ProgramExit{static_cast<int>(args[0].asInt())}; }

Value now(Library&, const Value*) {
  auto sinceStart = std::chrono::system_clock::now().time_since_epoch();
  return Value::ofFloat(std::chrono::duration<double>(sinceStart).count());
}

}  // namespace loonie::io
