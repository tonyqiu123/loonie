# Builds a long string one character at a time, then scans it.
def build(n):
    letters = "abcdefghij"
    text = ""
    for i in range(n):
        text = text + letters[i % 10]
    return text


def count_letter(text, letter):
    count = 0
    for i in range(len(text)):
        if text[i] == letter:
            count = count + 1
    return count


print(count_letter(build(100000), "c"))
