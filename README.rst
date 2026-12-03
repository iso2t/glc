Git Line Counter (GLC)
======================

GLC is a native command-line tool written in Cloth. It counts Git-tracked files
and the lines in their current working-tree contents, including local edits,
blank lines, and a final line without a newline.

Quick start
-----------

From the GLC source checkout, run this command to count the current directory
and group the results by file extension. Shuttle builds GLC and passes
everything after ``--`` to it.

.. code-block:: sh

    shuttle run -- --types .

Commands
--------

These examples use the installed ``glc`` executable. For installation
instructions, see `Build and install`_.

+-------------------------------------------+--------------------------------------------------------------------+
| Task                                      | Command                                                            |
+===========================================+====================================================================+
| Count tracked files and lines under the   | ``glc``                                                            |
| current directory                         |                                                                    |
+-------------------------------------------+--------------------------------------------------------------------+
| Count another local checkout              | ``glc "../my project"``                                            |
+-------------------------------------------+--------------------------------------------------------------------+
| Show file and line totals by extension    | ``glc --types .``                                                  |
+-------------------------------------------+--------------------------------------------------------------------+
| Count a remote repository using a         | ``glc --types https://github.com/iso2t/Cloth.git``                 |
| temporary shallow clone                   |                                                                    |
+-------------------------------------------+--------------------------------------------------------------------+
| Keep the clone for later scans            | ``glc --keep ./cloth-checkout https://github.com/iso2t/Cloth.git`` |
+-------------------------------------------+--------------------------------------------------------------------+
| Fast-forward the saved checkout and count | ``glc --pull ./cloth-checkout``                                    |
| it again                                  |                                                                    |
+-------------------------------------------+--------------------------------------------------------------------+
| Show help                                 | ``glc --help``                                                     |
+-------------------------------------------+--------------------------------------------------------------------+

Arguments and options
---------------------

::

    glc [-h] [-t] [--keep DIR | --pull] [repo]

+------------------------+-----------------------------------------------------------------+
| Argument or option     | How it works                                                    |
+========================+=================================================================+
| ``repo``               | A local directory or Git URL. Defaults to ``.``. For a URL, GLC |
|                        | shallow-clones the default branch and removes the temporary     |
|                        | checkout after the scan.                                        |
+------------------------+-----------------------------------------------------------------+
| ``-t``, ``--types``    | Group files by extension, ignoring case. Show each group’s file |
|                        | count, line count, and percentage of each total.                |
+------------------------+-----------------------------------------------------------------+
| ``--keep DIR``         | With a Git URL, keep the clone in ``DIR``. The directory must   |
|                        | be new or empty.                                                |
+------------------------+-----------------------------------------------------------------+
| ``--pull``             | With a local checkout, run ``git pull --ff-only`` from its      |
|                        | configured upstream before counting.                            |
+------------------------+-----------------------------------------------------------------+
| ``-h``, ``--help``     | Print command-line help and exit.                               |
+------------------------+-----------------------------------------------------------------+

Use ``--keep`` and ``--pull`` on separate runs. A failed clone or pull stops the
scan. During URL and ``--pull`` scans, GLC skips symbolic links that resolve
outside the checkout.

Example output
--------------

In this ``glc --types`` report, two of the three tracked files are Cloth
sources. They account for 60% of the lines.

::

    Total tracked files: 3
    Total lines: 10

    Extension           Files   File %      Lines   Line %
    .co                     2    66.7%          6    60.0%
    .c                      1    33.3%          4    40.0%

When GLC cannot read a tracked file, it includes that file in the file total,
counts zero lines for it, and reports its path on standard error.

Build and install
-----------------

Build from the repository root with a C-interop-capable Cloth compiler and
Shuttle, a matching Clang, and the C linker for your platform.

.. code-block:: sh

    shuttle build

On Windows with MinGW, use this command to link the MinGW support libraries
statically for a standalone executable.

.. code-block:: powershell

    shuttle build --cc .\scripts\static-gcc.cmd

Shuttle prints the executable path under ``build/<target-triple>/``. Copy
``glc`` or ``glc.exe`` to a directory on your ``PATH``. GLC needs Git on
``PATH`` at runtime.

Tests
-----

After building GLC, run the integration suite from the repository root with
Bash, Git, and a C compiler. On Windows, use Git Bash with MinGW on ``PATH``.

.. code-block:: bash

    bash tests/integration.sh

The suite runs GLC against temporary Git repositories, exercises clones and
pulls over local ``file://`` URLs, and checks progress in a real terminal. To
test a particular build, pass its executable path or set
``GLC_TEST_EXECUTABLE``. Set ``CC`` to select the C compiler for the terminal
test helper.

.. code-block:: bash

    bash tests/integration.sh ./build/x86_64-unknown-linux-gnu/glc
