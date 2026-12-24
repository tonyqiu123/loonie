#include "doc.h"

#include <algorithm>

namespace loonie {
namespace {

constexpr int kIndent = 2;

bool hasHardLine(const Docs& parts) {
  return std::ranges::any_of(parts, [](const Doc& doc) {
    if (const auto* line = std::get_if<Doc::Line>(&doc.node)) return line->hard;
    if (const auto* inner = std::get_if<Doc::Indent>(&doc.node)) return hasHardLine(inner->parts);
    return false;
  });
}

class Printer {
 public:
  Printer(const Docs& docs, int width) : width_(width) { pushAll(docs, 0, true); }

  std::string run() {
    while (!todo_.empty()) {
      Item item = todo_.back();
      todo_.pop_back();
      std::visit([&](const auto& node) { print(node, item); }, item.doc->node);
    }
    if (!out_.empty() && lineStart_ != out_.size()) newLine(0, false);
    alignComments();
    return std::move(out_);
  }

 private:
  struct Item {
    const Doc* doc;
    int indent;
    bool broken;  // whether the group around it is broken
  };

  void pushAll(const Docs& docs, int indent, bool broken) {
    for (size_t i = docs.size(); i-- > 0;) todo_.push_back({&docs[i], indent, broken});
  }

  void newLine(int indent, bool blank) {
    if (lineStart_ != out_.size()) {  // or else two breaks in a row, which are one
      endLine();
      out_ += '\n';
    }
    if (blank && !out_.empty() && !out_.ends_with("\n\n")) {
      alignComments();
      out_ += '\n';
    }
    lineStart_ = out_.size();
    pendingIndent_ = indent;
  }

  // Writes the comments of the current line.
  void endLine() {
    if (comments_.empty() || (!aligned_.empty() && aligned_.back().indent != pendingIndent_)) {
      alignComments();
    }
    if (comments_.empty()) return;
    aligned_.push_back({out_.size(), static_cast<int>(out_.size() - lineStart_), pendingIndent_});
    for (const std::string& comment : comments_) out_ += "  " + comment;
    comments_.clear();
    longest_ = std::max(longest_, static_cast<int>(out_.size() - aligned_.back().position));
  }

  // Moves the comments of the last few lines to the same column, if there is room.
  void alignComments() {
    int column = 0;
    for (const CommentedLine& line : aligned_) column = std::max(column, line.width);
    if (column + longest_ <= width_) {
      for (size_t i = aligned_.size(); i-- > 0;) {
        out_.insert(aligned_[i].position, column - aligned_[i].width, ' ');
        lineStart_ += column - aligned_[i].width;
      }
    }
    aligned_.clear();
    longest_ = 0;
  }

  void put(std::string_view text) {
    if (lineStart_ == out_.size()) out_.append(pendingIndent_, ' ');
    out_ += text;
  }

  void print(const std::string& text, const Item&) { put(text); }
  void print(const Doc::LineComment& comment, const Item&) { comments_.push_back(comment.text); }
  void print(const Doc::IfBroken& node, const Item& item) {
    if (item.broken) put(node.text);
  }
  void print(const Doc::Line& line, const Item& item) {
    if (line.hard || item.broken) {
      newLine(item.indent, line.blank);
    } else if (line.space) {
      put(" ");
    }
  }
  void print(const Doc::Indent& node, const Item& item) {
    pushAll(node.parts, item.indent + (item.broken ? kIndent : 0), item.broken);
  }
  void print(const Doc::Group& node, const Item& item) {
    pushAll(node.parts, item.indent, node.broken || !fits(node));
  }

  // Whether the group and what follows it reach the next line break in time.
  bool fits(const Doc::Group& group) const {
    int column = static_cast<int>(out_.size() - lineStart_);
    if (column == 0) column = pendingIndent_;
    int room = width_ - column;
    std::vector<Item> ahead;
    auto push = [&](const Docs& docs, bool broken) {
      for (size_t i = docs.size(); i-- > 0;) ahead.push_back({&docs[i], 0, broken});
    };
    push(group.parts, false);
    size_t rest = todo_.size();
    while (room >= 0) {
      if (ahead.empty()) {
        if (rest == 0) return true;
        ahead.push_back(todo_[--rest]);
      }
      Item item = ahead.back();
      ahead.pop_back();
      if (const auto* text = std::get_if<std::string>(&item.doc->node)) {
        room -= static_cast<int>(text->size());
      } else if (const auto* line = std::get_if<Doc::Line>(&item.doc->node)) {
        if (line->hard || item.broken) return true;
        if (line->space) --room;
      } else if (const auto* extra = std::get_if<Doc::IfBroken>(&item.doc->node)) {
        if (item.broken) room -= static_cast<int>(extra->text.size());
      } else if (const auto* inner = std::get_if<Doc::Group>(&item.doc->node)) {
        push(inner->parts, inner->broken || item.broken);
      } else if (const auto* indented = std::get_if<Doc::Indent>(&item.doc->node)) {
        push(indented->parts, item.broken);
      }
    }
    return false;
  }

  int width_;
  std::vector<Item> todo_;  // a stack, the next one is last
  std::string out_;
  size_t lineStart_ = 0;
  int pendingIndent_ = 0;  // written before the first text of a line
  std::vector<std::string> comments_;  // for the end of the current line

  // The lines right above the current one that end with a comment and have the same indent.
  struct CommentedLine {
    size_t position;  // where the code ends in out_
    int width;        // of the code
    int indent;
  };
  std::vector<CommentedLine> aligned_;
  int longest_ = 0;  // comment among them
};

}  // namespace

Doc group(Docs parts) {
  bool broken = hasHardLine(parts);
  return {Doc::Group{std::move(parts), broken}};
}

Doc indent(Docs parts) { return {Doc::Indent{std::move(parts)}}; }

std::string layout(const Docs& docs, int width) { return Printer(docs, width).run(); }

}  // namespace loonie
