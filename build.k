project "glc" version="0.1.0" {
    target "executable" entry="src/main.co" {
        native "c" {
            source "src/include/bytes.c"
            source "src/include/files.c"
            source "src/include/git.c"
            source "src/include/progress.c"
        }
    }
}
