Git Line Counter (GLC)
======================

GLC is a native Cloth command that counts files tracked by Git and the lines
in their working-tree contents. Counts include blank lines, local edits, and
a final line without a newline. Untracked files are ignored.

Build
-----

From the repository root, build with a C-interop-capable Cloth compiler and
Shuttle, a matching Clang, and the native C linker for your platform.

::

    shuttle build

Shuttle prints the executable path under ``build/<target-triple>/``.
On Windows with MinGW, this command links the MinGW support libraries
statically for a standalone executable.

::

    shuttle build --cc .\scripts\static-gcc.cmd

To install GLC, copy the resulting ``glc`` or ``glc.exe`` into a directory on
your ``PATH``. The built executable needs Git on ``PATH`` at runtime. You can
also build and run from the source checkout in one command.

::

    shuttle run -- --types .

Usage
-----

Run ``glc`` in a working tree to see its tracked file and line totals.
Pass a path to scan another working tree. Add ``--types`` (or ``-t``) to see the
file and line percentages for each extension. Extension matching ignores case.

::

    glc
    glc --types /path/to/repo

Pass a Git URL to count a shallow clone of the default branch. GLC removes
the temporary checkout after the scan. Use ``--keep DIR`` to keep the checkout
in a new or empty directory. Use ``--pull`` on a saved checkout to fast-forward
its current branch before counting.

::

    glc --types https://github.com/iso2t/Cloth.git
    glc --keep ./cloth-checkout https://github.com/iso2t/Cloth.git
    glc ./cloth-checkout
    glc --pull ./cloth-checkout

GLC reports unreadable tracked files on standard error. A failed clone or
pull exits before producing a count. For URL and ``--pull`` scans, symbolic
links that resolve outside the checkout are reported as skipped.
Run ``glc --help`` for the full command synopsis.

Tests
-----

Build GLC, then run the integration suite from the repository root using
Bash, Git, and a C compiler. On Windows, use Git Bash with MinGW on ``PATH``.

::

    bash tests/integration.sh

The suite uses the build for the host operating system. If several builds
are present for that system, pass the executable path as an argument or set
``GLC_TEST_EXECUTABLE``. Set ``CC`` to select the compiler for the terminal
test helper.

::

    bash tests/integration.sh ./build/x86_64-unknown-linux-gnu/glc

Tests create local Git repositories, check reports and exit codes, and
observe live progress in a real terminal. Clone and pull fixtures use local
``file://`` URLs.
