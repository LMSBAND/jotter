# Jotter's R session: one R that stays for a document's R cells, so that what
# one cell makes the next one has. It speaks with Jotter the way the Python
# session does (kernel_worker.py):
#
#   requests, one JSON object a line on standard input:
#     {"op": "exec", "id": n, "code": "...", "figdir": "..."}
#     {"op": "eval", "id": n, "exprs": ["...", ...], "figdir": "..."}     live values in the text
#     {"op": "chdir", "path": "..."}
#     {"op": "env", "set": {NAME: value}, "unset": [NAME]}
#   what a cell prints goes to standard output as it is; between it come
#   control records, \x1e<token>{json}\n:
#     {"type": "ready", "pid": n, "r": "4.5.2"}
#     {"type": "image", "name": "out-xxxxxxxxxxxx.png"}     a plot, written into figdir
#     {"type": "error", "text": "..."}
#     {"type": "values", "values": [{"ok": bool, "text": "..."} or {"ok": true, "image": name}, ...]}
#     {"type": "done", "id": n, "ok": bool}
#
# Base R only. Everything here lives in one environment of its own: the
# cells' own names are the global ones, and none of these are among them.

local({
    token <- Sys.getenv("JOTTER_KERNEL_TOKEN")
    Sys.unsetenv("JOTTER_KERNEL_TOKEN")
    mark <- paste0("\x1e", token)

    # ---- JSON, as much of it as is spoken here -------------------------------
    quoted <- function(s) {
        s <- enc2utf8(as.character(s))
        s <- gsub("\\", "\\\\", s, fixed = TRUE)
        s <- gsub("\"", "\\\"", s, fixed = TRUE)
        s <- gsub("\n", "\\n", s, fixed = TRUE)
        s <- gsub("\r", "\\r", s, fixed = TRUE)
        s <- gsub("\t", "\\t", s, fixed = TRUE)
        s <- gsub("[[:cntrl:]]", "", s)
        paste0("\"", s, "\"")
    }
    send <- function(...) {
        fields <- list(...)
        parts <- character(0)
        for (name in names(fields)) {
            v <- fields[[name]]
            parts <- c(parts, paste0(quoted(name), ":",
                                     if (inherits(v, "json")) unclass(v)        # (JSON already)
                                     else if (is.character(v)) quoted(v)
                                     else if (is.logical(v)) (if (isTRUE(v)) "true" else "false")
                                     else format(v, scientific = FALSE)))
        }
        cat(mark, "{", paste(parts, collapse = ","), "}\n", sep = "")
        flush(stdout())
    }
    unescape <- function(s) {
        m <- gregexpr("\\\\(u[0-9a-fA-F]{4}|.)", s, perl = TRUE)
        found <- regmatches(s, m)[[1]]
        if (length(found)) {
            regmatches(s, m) <- list(vapply(found, function(e) {
                ch <- substr(e, 2, 2)
                switch(ch, n = "\n", t = "\t", r = "\r", b = "\b", f = "\f",
                       u = intToUtf8(strtoi(substr(e, 3, 6), 16L)), ch)
            }, "", USE.NAMES = FALSE))
        }
        s
    }
    parse_json <- function(text) {
        pos <- 1L
        n <- nchar(text)
        rest <- function() substr(text, pos, n)
        skip <- function() pos <<- pos + attr(regexpr("^[ \t\r\n]*", rest()), "match.length")
        string <- function() {
            len <- attr(regexpr("^\"(?:[^\"\\\\]++|\\\\.)*+\"", rest(), perl = TRUE), "match.length")
            if (len < 2L) stop("not JSON")
            raw <- substr(text, pos + 1L, pos + len - 2L)
            pos <<- pos + len
            unescape(raw)
        }
        value <- function() {
            skip()
            ch <- substr(text, pos, pos)
            if (ch == "{") {
                pos <<- pos + 1L
                out <- list()
                skip()
                if (substr(text, pos, pos) == "}") {
                    pos <<- pos + 1L
                    return(out)
                }
                repeat {
                    skip()
                    key <- string()
                    skip()
                    pos <<- pos + 1L                    # the colon
                    v <- value()
                    if (!is.null(v)) out[[key]] <- v
                    skip()
                    ch <- substr(text, pos, pos)
                    pos <<- pos + 1L
                    if (ch != ",") break
                }
                out
            } else if (ch == "[") {
                pos <<- pos + 1L
                out <- list()
                skip()
                if (substr(text, pos, pos) == "]") {
                    pos <<- pos + 1L
                    return(out)
                }
                repeat {
                    out[[length(out) + 1L]] <- value()
                    skip()
                    ch <- substr(text, pos, pos)
                    pos <<- pos + 1L
                    if (ch != ",") break
                }
                out
            } else if (ch == "\"") {
                string()
            } else {
                len <- attr(regexpr("^[-+0-9.eEa-z]+", rest()), "match.length")
                if (len < 1L) stop("not JSON")
                word <- substr(text, pos, pos + len - 1L)
                pos <<- pos + len
                switch(word, true = TRUE, false = FALSE, null = NULL, as.numeric(word))
            }
        }
        value()
    }

    # ---- plots ----------------------------------------------------------------
    # A plot opens a picture file of its own accord (there is no screen): one
    # in a folder that is the running cell's. When the cell is done its
    # pictures are put beside the document, under names made from what is in
    # them, and Jotter is told.
    plots <- NULL
    options(device = function(...) {
        grDevices::png(file.path(plots, "plot-%03d.png"), width = 6.4, height = 4.8, units = "in", res = 192)
    })
    collect_plots <- function(figdir) {     # the names they have beside the document
        tryCatch(grDevices::graphics.off(), error = function(e) NULL)
        names <- character(0)
        for (f in sort(list.files(plots, full.names = TRUE))) {
            size <- file.info(f)$size
            if (is.na(size) || size == 0) next
            name <- paste0("out-", substr(unname(tools::md5sum(f)), 1, 12), ".png")
            dir.create(figdir, recursive = TRUE, showWarnings = FALSE)
            if (!file.exists(file.path(figdir, name))) file.copy(f, file.path(figdir, name))
            names <- c(names, name)
        }
        unlink(plots, recursive = TRUE)
        names
    }
    show_plots <- function(figdir) {
        for (name in collect_plots(figdir)) send(type = "image", name = name)
    }

    # ---- live values -------------------------------------------------------------
    # A value as the text shows it: on one line, a number without a tail of
    # digits nobody asked for, the members of a vector with commas between. For
    # more than that the expression formats it itself (format(total, big.mark = ",")).
    shown <- function(v) {
        if (is.factor(v)) v <- as.character(v)
        text <- if (is.atomic(v) && is.null(dim(v)) && length(v) >= 1L) {
            each <- if (is.object(v)) format(v)
                    else if (is.double(v)) vapply(v, function(x) {
                        if (is.finite(x) && x == round(x) && abs(x) < 1e15) format(x, scientific = FALSE, trim = TRUE)
                        else formatC(x, digits = 6, format = "g")
                    }, "")
                    else as.character(v)
            paste(each, collapse = ", ")
        } else {
            paste(utils::capture.output(print(v)), collapse = " ")
        }
        text <- gsub("[[:space:]]+", " ", trimws(text))
        if (nchar(text) > 300) paste0(substr(text, 1, 299), "\u2026") else text
    }
    # ...or as a picture, if working it out draws one.
    evaluate <- function(expr, figdir) {
        plots <<- tempfile("jotter-plots-")
        dir.create(plots)
        tryCatch({
            v <- suppressWarnings(withVisible(eval(parse(text = expr, keep.source = FALSE), globalenv())))
            if (v$visible && inherits(v$value, c("ggplot", "trellis", "recordedplot"))) print(v$value)
            pictures <- collect_plots(figdir)
            if (length(pictures)) paste0("{\"ok\":true,\"image\":", quoted(pictures[1]), "}")
            else paste0("{\"ok\":true,\"text\":", quoted(shown(v$value)), "}")
        }, error = function(e) {
            collect_plots(figdir)
            paste0("{\"ok\":false,\"text\":", quoted(paste0("Error: ", conditionMessage(e))), "}")
        }, interrupt = function(e) "{\"ok\":false,\"text\":\"Stopped.\"}")
    }

    # ---- a cell ----------------------------------------------------------------
    # As at R's own prompt: each expression in turn, what it comes to printed
    # unless it is invisible, warnings and messages where they happen, and the
    # first error ends the cell.
    run_cell <- function(code, figdir) {
        plots <<- tempfile("jotter-plots-")
        dir.create(plots)
        on.exit(show_plots(figdir))
        exprs <- tryCatch(parse(text = code, keep.source = FALSE), error = function(e) {
            send(type = "error", text = sub("^<text>:", "line ", conditionMessage(e)))
            NULL
        })
        if (is.null(exprs)) return(FALSE)
        for (expr in exprs) {
            ok <- tryCatch({
                withCallingHandlers({
                    v <- withVisible(eval(expr, globalenv()))
                    if (v$visible) {
                        if (isS4(v$value)) methods::show(v$value) else print(v$value)
                    }
                }, warning = function(w) {
                    cat("Warning: ", conditionMessage(w), "\n", sep = "")
                    invokeRestart("muffleWarning")
                }, message = function(m) {
                    cat(conditionMessage(m))
                    invokeRestart("muffleMessage")
                })
                TRUE
            }, error = function(e) {
                call <- conditionCall(e)
                where <- if (is.null(call)) "" else paste0(" in ", paste(deparse(call), collapse = " "))
                if (nchar(where) > 80) where <- paste0(substr(where, 1, 77), "...")
                send(type = "error", text = paste0("Error", where, ": ", conditionMessage(e)))
                FALSE
            }, interrupt = function(e) {
                send(type = "error", text = "Stopped.")
                FALSE
            })
            if (!ok) return(FALSE)
        }
        TRUE
    }

    # ---- as R is set up for cells ------------------------------------------------
    # Text is UTF-8 on its way here and back, whatever the machine is set to
    # (where it is set to nothing, R would print anything but ASCII as <U+00E9>).
    if (!isTRUE(l10n_info()[["UTF-8"]])) {
        for (locale in c("C.UTF-8", "en_US.UTF-8", "UTF-8")) {
            if (nzchar(suppressWarnings(Sys.setlocale("LC_CTYPE", locale)))) break
        }
    }
    options(menu.graphics = FALSE, help_type = "text", width = 100,
            pager = function(files, header, title, delete.file) {      # help, and whatever else would wait at a pager
                for (f in files) cat(readLines(f, warn = FALSE), sep = "\n")
                if (isTRUE(delete.file)) unlink(files)
            })
    if (identical(unname(getOption("repos")["CRAN"]), "@CRAN@"))        # install.packages() without asking where from
        options(repos = c(CRAN = "https://cloud.r-project.org"))
    # A library of its own to install into, where R's is not to be written to:
    # the one R names for the user (which Jotter sets, for the R it comes with).
    writable <- any(file.access(.libPaths(), 2) == 0)
    own <- path.expand(Sys.getenv("R_LIBS_USER"))
    if (nzchar(own) && !(own %in% normalizePath(.libPaths(), mustWork = FALSE)) && (!writable || nzchar(Sys.getenv("JOTTER_R_LIBRARIES")))) {
        dir.create(own, recursive = TRUE, showWarnings = FALSE)
        if (dir.exists(own)) .libPaths(c(own, .libPaths()))
    }
    # The R Jotter comes with, on Linux: packages ready-made for the Ubuntu it
    # was built on (where there are none, R builds them, which needs compilers).
    binaries <- Sys.getenv("JOTTER_R_BINARIES")
    if (nzchar(binaries)) {
        options(repos = c(CRAN = binaries),
                HTTPUserAgent = sprintf("R/%s R (%s)", getRversion(),
                                        paste(getRversion(), R.version$platform, R.version$arch, R.version$os)))
    }

    send(type = "ready", pid = Sys.getpid(), r = paste(R.version$major, R.version$minor, sep = "."))
    control <- file("stdin", "r")
    repeat {
        line <- tryCatch(readLines(control, n = 1L, warn = FALSE, encoding = "UTF-8"), interrupt = function(e) NA_character_)
        if (length(line) == 0L) break           # Jotter has gone
        if (is.na(line) || !nzchar(line)) next
        req <- tryCatch(parse_json(line), error = function(e) list())
        op <- req$op
        if (is.null(op)) next
        if (op == "chdir") {
            tryCatch(setwd(req$path), error = function(e) NULL)
        } else if (op == "env") {
            for (name in unlist(req$unset)) Sys.unsetenv(name)
            if (length(req$set)) do.call(Sys.setenv, req$set)
        } else if (op == "exec") {
            ok <- tryCatch(run_cell(req$code, req$figdir), interrupt = function(e) FALSE)
            send(type = "done", id = req$id, ok = isTRUE(ok))
        } else if (op == "eval") {
            values <- vapply(unlist(req$exprs), function(expr) evaluate(expr, req$figdir), "", USE.NAMES = FALSE)
            send(type = "values", values = structure(paste0("[", paste(values, collapse = ","), "]"), class = "json"))
            send(type = "done", id = req$id, ok = TRUE)
        } else if (!is.null(req$id)) {
            send(type = "done", id = req$id, ok = FALSE)
        }
    }
})
