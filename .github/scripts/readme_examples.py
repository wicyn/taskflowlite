"""Extract the quick start and executable C++ snippets for the package consumer test."""
from pathlib import Path
import re
import sys


def main(source, quick_start, sections):
    blocks = re.findall(r"^```cpp[ \t]*\n(.*?)^```[ \t]*$", source.read_text(encoding="utf-8"),
                        flags=re.MULTILINE | re.DOTALL)
    if len(blocks) < 2 or "int main()" not in blocks[0]:
        raise ValueError(f"{source} must begin with a complete C++ quick start")
    quick_start.write_text(blocks[0], encoding="utf-8")
    body = "\n".join("{\n" + block + "}\n" for block in blocks[1:])
    sections.write_text("#include <taskflowlite/taskflowlite.hpp>\n#include <iostream>\n"
                        "#include <cstdint>\n#include <stdexcept>\n"
                        "int main() {\n    tfl::Executor executor(4);\n" + body + "}\n",
                        encoding="utf-8")


if __name__ == "__main__":
    main(*(Path(arg) for arg in sys.argv[1:]))
