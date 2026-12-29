# watch

Tells your program when files change, and gives the lines of a file as it grows, for [BinX](https://binx-lang.org). In Go this is `fsnotify` and `nxadm/tail`, in Rust `notify` with its debouncer. PHP has `inotify_init` for Linux; in a Laravel project the same work is done by what runs behind `npm run dev` and `queue:listen`.

```binx
import watch

let w = watch.tree("src").only(["*.bx"]).start()
for batch in w.batches {
  for change in batch.changes {
    print(change.text())               // written: src/main.bx
  }
}

for line in watch.tail("app.log").start().lines {
  print(line?.text)                    // as `tail -F`: rotated or emptied, it goes on
}
```

- **Nothing is missed**: not the files in a folder that was made a moment ago, nor what happened while the system had too much to say.
- **Told as people mean it**: an editor that saves through another file is one `written`, a rename is one change with both names, and a hundred changes in a moment are one batch.
- **Whole trees**, on Linux and on a Mac, with patterns and `.gitignore`. Where the system tells nothing (network disks, some containers and sandboxes), it compares by itself.
- **It comes back**: a folder or a log that is removed, replaced or turned to another place by a link is followed when it's there again.
- **Problems say what to do**: a limit of the system that is reached names the command that raises it.

## Installing

```sh
binx add github.com/binx-packages/watch
binx allow watch
```

## Contents

- [Watching](#watching)
- [What is told](#what-is-told)
- [Which files](#which-files)
- [The light mode, for hot reload](#the-light-mode-for-hot-reload)
- [When it's told](#when-its-told)
- [A watch that runs](#a-watch-that-runs)
- [Following a file](#following-a-file)
- [Every setting](#every-setting)
- [Permissions](#permissions)
- [Compared with Go and Rust](#compared-with-go-and-rust)
- [Speed](#speed)
- [How it works](#how-it-works)
- [Limits](#limits)
- [Tests](#tests)

## Watching

| | |
|---|---|
| `watch.tree("src")` | A folder with all that is in its folders |
| `watch.folder("uploads")` | Only what is right in the folder |
| `watch.file(".env")` | One file. It doesn't have to be there yet; its folder does |

Several go together, `watch.tree("src").tree("views").file(".env")`. Nothing happens until `start()`. From then on nothing is missed: a change made one line later is told.

```binx
let w = watch.tree("src").file(".env").start()

match w.next_within(5_000) {
  Message(batch) -> print("{batch.changes.len()} changes")
  TimedOut -> print("quiet for five seconds")
  Closed -> print("the watch is closed")
}
w.close()
```

`w.next()` waits as long as it takes, and gives none when the watch is closed. `for batch in w.batches` does the same in a loop. Or give a function, and it starts, calls it and never comes back, until the function fails:

```binx
watch.tree("orders").only(["*.json"]).run(fn(batch) -> ! {
  for path in batch.paths() {
    print(path)
  }
})
```

A disk that doesn't answer for a while (permissions that change, a network) isn't told as if everything was removed: it's a problem in a batch, once, and what was known stays.

`start()` fails with `NotFound` when a folder isn't there, `Forbidden` when it can't be read, and `Unavailable` when the system has no room for another watch.

## What is told

A `Batch` is what happened together:

| | |
|---|---|
| `changes` | The changes, in an order in which they can be followed: folders before what is in them, what went at the end |
| `lost` | The system had too much to say, and lost some of it. Everything was looked at again, so `changes` is right about what is there now; what came and went in between isn't in it |
| `problems` | What couldn't be read or watched, each with its `path` and `error`. The rest goes on. A limit of the system is said once for a batch |
| `began` | When the first of it was noticed |
| `has(watch.Removed)` | Whether one of the changes is of that kind |
| `paths()` | Each path once |

A `Change`:

| | |
|---|---|
| `kind` | See below |
| `path` | From the folder that you gave: `src/main.bx` when it was `src` |
| `inside` | The path in that folder: `main.bx` |
| `old_path` | Before a rename |
| `what` | `watch.File`, `Folder`, `Link` or `Other`; also `is_file()` and `is_folder()` |
| `now`, `before` | An `Info`: `size`, `changed()`, `permissions()`, `owner`, `group`, `same_file(other)`. `now` is none when it has gone, `before` none when it's new |
| `along` | It came, went or moved with the folder it's in |
| `name()`, `text()` | `"main.bx"`, and `"renamed: src/a.bx -> src/b.bx"` |
| `bytes()`, `old_bytes()` | The path as the disk has it: for a name that isn't UTF-8, which has `�` in `path` |

The kinds, each with its text (`change.kind == watch.Made`, or `"{change.kind}"`):

| Kind | Text | |
|---|---|---|
| `Made` | `made` | It wasn't there before, or came from outside |
| `Written` | `written` | Its contents; or another file took its name, as editors save |
| `Renamed` | `renamed` | From `old_path` to `path`, in what is watched |
| `Removed` | `removed` | Or moved to the outside |
| `Permissions` | `permissions` | Or its owner |
| `Found` | `found` | It was there at the start: only with `existing()` |
| `Attributes` | `attributes` | Something else kept beside a file. Only when you ask for it |
| `Opened`, `Read`, `Closed`, `ClosedUnwritten` | `opened`, `read`, `closed`, `closed-unwritten` | Only when you ask for them, and only on Linux. `closed` comes after writing: the file is whole |

## Which files

```binx
let w = watch.tree(".")
  .only(["*.bx", "views/**/*.html"])
  .ignore(["node_modules/", "*.tmp"])
  .gitignore()
  .start()
```

A pattern without a `/` is a name in any folder, and one with a `/` is a path in the folder that is watched, as in `.gitignore`. The signs are those of [glob](https://github.com/binx-packages/glob). A folder that is left out isn't read or listened to, so it costs nothing.

`gitignore()` leaves out what git does, and `.git`: every `.gitignore` in the tree and above it up to the top of the repository, and `.git/info/exclude`. When a `.gitignore` changes, the new rules count at once; names that begin or stop to count by them are no change on the disk, so nothing is said about those.

`kinds(["made", "removed"])` tells only those, `also(["closed"])` those as well, and `filter(fn(change) => change.is_file())` asks you. `folders_whole()` tells a folder that came, went or moved as one change, without all that is in it.

A link is a thing of its own: it's told when it leads somewhere else. With `follow_links()` the folders that links lead to are watched as well, and never in circles.

`existing()` first tells what is there already, as `found`: for a program that has to work through a folder and then go on with what comes, without a gap between the two.

## The light mode, for hot reload

A program that reloads a page or builds a site again only has to know that something changed, and it should be ready at once:

```binx
let w = watch.tree(".").light().ignore(["node_modules/"]).only(["*.js", "*.css"]).start()
for batch in w.batches {
  print("reload: {batch.paths().join(", ")}")
}
```

`light()` reads no files when it starts. A name is known from its first change on, and then compared like in the normal mode. Until then:

| | Normal | `light()` |
|---|---|---|
| Made, written, removed, permissions | yes | yes |
| `before` of a change | yes | none the first time |
| A rename as one change | yes | on Linux; on a Mac `removed` and `made` the first time |
| A file that an editor replaces when it saves | `written` | can be `made` the first time |
| The system had too much to say (`lost`) | everything is looked at again | only what is known: build everything again |

On a Mac a file made shortly before the start can be told as `made` when it changes. So with `light()`, take `made` and `written` both as "it changed".

A new folder is read as a whole, so nothing in it is missed. Where the system tells nothing (a disk on another computer), everything is read and compared as in the normal mode. `existing()`, `contents()` and `by("polling")` need the files, so `start()` refuses them together with `light()`.

## When it's told

A save, a `git checkout` or a build changes many files in a moment. They are told together once nothing has changed for 50 ms, and never later than a second after the first of them. `quiet(200)` and `at_latest(5_000)` change that.

What came and went in between isn't told, and what was made and then written is only `made`: a batch says how things are now, compared with the batch before.

`quiet(0)` tells each change by itself, in the order the system says them, with those that came and went too.

A file is told when it was written to, and it may not be whole yet. For a program that reads what others drop in a folder, either they write under another name and rename it (then `only(["*.json"])` sees whole files alone), or on Linux you wait for `closed`.

## A watch that runs

| | |
|---|---|
| `add_tree(path)`, `add_folder(path)`, `add_file(path)` | Watches one more |
| `remove(path)` | Stops watching one, written as it was given. `NotFound` when it isn't one |
| `watched()` | Each one with its `path`, `reach`, `is_there`, and `compared`: whether some of it is compared because the system tells nothing about it |
| `look()` | Looks at everything now. When it returns, what it found is among the batches, if `buffer` had room; otherwise it follows as you read |
| `close()` | Stops. Batches that nobody took can still be read |

A watch can be given to other processes: they all ask the same one. When batches aren't taken, 16 wait, and after that changes are joined until there is room. Memory doesn't grow with a slow reader.

## Following a file

```binx
let t = watch.tail("storage/logs/laravel.log").last(10).start()
for got in t.lines {
  let line = got?
  if line.text.contains("ERROR") {
    print("{line.path}:{line.number} {line.text}")
  }
}
```

It begins at the end, as `tail -F`. When the file is rotated, the old one is read to its end and then the new one from its start; one that is emptied (`copytruncate`) is read from its start again, also when it has already grown longer than before. `watch.tail_all([...])` follows several at once.

| | |
|---|---|
| `from_start()` | Everything that is in the file, and then what comes |
| `last(10)` | The last lines first |
| `from_position(4_096)` | From so many bytes after the start |
| `after(mark)` | Goes on after a line that was read before: keep `line.mark()` in a file or a database. When another file has the name by now, or it was emptied, it's read from its start |
| `once()` | Ends at the end of the files, and doesn't wait for more |
| `this_file()` | Follows the file and not its name, as `tail -f`: ends when the name leads to another file, or to none |
| `must_exist()` | Fails when a file isn't there. Without it, it's read once it comes |
| `longest(bytes)` | A longer line comes in parts: 262,144 |
| `unfinished(ms)` | Gives a line without its end after so long, for a prompt or a progress bar. 0: waits for the end |
| `limit(100, "wait")` | At most so many lines a second. The others come later, or with `"skip"` are left out |
| `tick(ms)` | How often it looks: 50 |
| `buffer(lines)` | So many lines wait for a slow reader, and then reading waits: 256 |

`next()`, `next_within(ms)` and `lines` give a `Line!`. A file that can't be read is such a failure, once, and the tail goes on. `finish()` ends it once everything that is in the files now has been read, `close()` at once. `run(fn(line) -> ! { ... })` calls your function with each line.

A `Line`:

| | |
|---|---|
| `text` | Without its end (`\n` or `\r\n`). Bytes that aren't UTF-8 are `�`; `bytes()` has them |
| `path`, `number` | Which file, and which line since it was opened |
| `start`, `end` | Where it is in the file, in bytes |
| `whole` | false for a part of a long line, and for one without its end |
| `is_new_file` | The first line of a file that took the name or was emptied |
| `skipped` | Bytes left out before it, by `limit(n, "skip")` |
| `read_at` | When it was read |
| `mark()` | For `after()` |

A named pipe (`mkfifo`) can be followed too, and goes on when the next writer comes.

## Every setting

Of a watch, with what counts when you say nothing:

| Setting | | |
|---|---|---|
| `only`, `ignore`, `gitignore`, `follow_links`, `kinds`, `also`, `filter`, `folders_whole`, `existing` | | [Which files](#which-files) |
| `light()` | off | [Reads no files at the start](#the-light-mode-for-hot-reload) |
| `missing()` | off | A folder that isn't there is no failure: it's told when it comes |
| `quiet(ms)` | 50 | Tells once nothing has changed for so long. 0: each change by itself |
| `at_latest(ms)` | 1,000 | But never later than this after the first |
| `tick(ms)` | 20 | How often the system is asked, where it can't wake the program (`"c": "isolated"`) |
| `by(...)` | `"automatic"` | Who says that something changed: `"system"` alone, or `"polling"`: comparing alone |
| `every(ms)` | 1,000 | How often to compare, where the system tells nothing, and to look for a watched folder that is gone. While the system tells of everything, 30 times less often: only for a folder further up that gets another name. 0: only when you call `look()` |
| `contents()` | off | A file is written when its bytes are other ones, whatever its dates say. Reads every file |
| `most(names)` | 2,000,000 | A tree with more names is refused |
| `buffer(batches)` | 16 | So many wait for a slow reader |
| `queue(bytes)` | 16 MB | What may wait between the system and this package |
| `largest_gitignore(bytes)` | 1 MB | A larger one isn't read |

## Permissions

`binx check --permissions` shows one: **`c`**. BinX can't yet ask a system for changes, so 1,000 lines of C in the folder `c/` do. That C also reads the names, sizes and dates in the folders you name, and that is why there is no `files` in the list: a permission for C is a permission for anything, and that has to be said.

What it does with it: it reads folders and `.gitignore` files, and the contents of files only for `contents()` and `tail`. It never writes, removes or connects to anything, and never runs a program. The [sandbox](https://github.com/binx-lang/compiler/blob/main/docs/sandbox.md) holds C too: give your program only the folders that it watches. On a Mac a sandbox also refuses the system's own messages about changes; then the package compares by itself (`watched()` says `compared`).

[glob](https://github.com/binx-packages/glob), which comes along, needs nothing.

## Compared with Go and Rust

With [fsnotify](https://github.com/fsnotify/fsnotify) 1.10.1 and [tail](https://github.com/nxadm/tail) 1.4.11 of Go, and [notify](https://github.com/notify-rs/notify) 9.0.1 with notify-debouncer-full 0.8.0 of Rust:

| Watching | watch | fsnotify | notify with its debouncer |
|---|---|---|---|
| Made, written, removed, permissions | yes | yes | yes |
| A rename as one change with both names | yes | two events, the old name isn't given | yes |
| Whole trees | yes | folder by folder, by you | yes |
| Files in a folder made a moment ago | yes | you have to look | yes |
| Changes joined after some quiet | yes | by you | yes |
| A new file that takes a name, as editors save | one `written` | create | rename |
| The queue was full | everything is looked at again, and `lost` says so | an error | a mark on the event; looking is up to you |
| A watched folder that is removed and comes back | yes | watch it again | on a Mac or by polling; on Linux watch it again |
| One file, also when it's replaced | yes | watch its folder | watch its folder |
| ... or reached through links that turn (Kubernetes) | yes | watch each folder | watch each folder |
| Patterns, `.gitignore` | yes | no | no |
| Size, date and permissions, before and after | yes | no | no |
| By polling, by contents, only when you ask | yes | no | yes |
| Polling chosen by itself where the system tells nothing | yes | no | no |
| Opened, read, closed | on Linux | no | on Linux |
| What was there at the start | `existing` | no | only by polling |
| Its own number for each path, events as JSON | no | no | yes |
| Windows, BSD | no | yes | yes |

| Following a file | watch | nxadm/tail |
|---|---|---|
| Rotated, emptied, removed and back | yes | yes |
| Emptied and longer again between two looks | yes | no |
| From the end, the start, a place in bytes | yes | yes |
| The last lines (`tail -n`) | yes | no |
| Goes on after a mark, and knows when it's another file | yes | by you |
| Several files at once | yes | one each |
| Lines without an end, long lines, a limit a second, pipes | yes | yes |
| Woken by the system | no, it looks every 50 ms | yes, or every 250 ms |

## Speed

Measured on 2026-12-29, with BinX, Go 1.25 (`fsnotify`) and Rust 1.100 (`notify` 9) taking turns: the best of 21 starts, and of three rounds for the rest. The Mac is an Apple M1 with little else to do; Linux is a container on it (ARM). The tree has 20,000 files in 1,000 folders. `bench/run.py` repeats it.

There are two jobs. **Light** says which files change: `light()`, fsnotify, and notify by itself. **Normal** also follows what is renamed, and for that it learns at its start what is there: this package without `light()`, and notify with its `notify-debouncer-full`. Go's fsnotify has no such thing.

| On a Mac | watch | fsnotify | notify |
|---|---|---|---|
| Light: to start | 2.9 ms | 527 ms | **1.6 ms** |
| Light: most memory | 9 MB | 22 MB | **5 MB** |
| Normal: to start | **17 ms** | | 71 ms |
| Normal: most memory | 14 MB | | **12 MB** |
| One change is seen, `quiet(0)` | 13 ms | **0.5 ms** | 13 ms |
| One change is told after 50 ms of quiet | 69 ms | | **67 ms** |
| 5,000 new files, until each is told | 412 ms | 448 ms | **386 ms** |
| CPU for an hour of nothing | 0.06 s | **0.00 s** | **0.00 s** |

| On Linux | watch | fsnotify | notify |
|---|---|---|---|
| Light: to start | **5.6 ms** | 11.6 ms | 9.9 ms |
| Light: most memory | **2.5 MB** | 5.9 MB | 3.1 MB |
| Normal: to start | 11.1 ms | | **9.8 ms** |
| Normal: most memory | 4.5 MB | | **2.8 MB** |
| One change is seen, `quiet(0)` | 0.18 ms | **0.10 ms** | **0.10 ms** |
| One change is told after 50 ms of quiet | **52 ms** | | 59 ms |
| 5,000 new files, until each is told | 79 ms | 90 ms | **77 ms** |
| CPU for an hour of nothing | 0.1 s | **0.00 s** | **0.00 s** |

| Following a file: 500,000 lines, 35 MB | watch | nxadm/tail |
|---|---|---|
| CPU on a Mac | **322 ms** | 1,127 ms |
| CPU on Linux | **302 ms** | 369 ms |
| Most memory | **3 to 4 MB** | 8 to 10 MB |

Said plainly: `light()` starts first on Linux and a millisecond after notify on a Mac. The normal mode starts four times sooner than notify's on a Mac, and just after it on Linux. notify takes less memory, except beside `light()` on Linux. The part of a second that an hour of nothing takes is BinX itself, whose cores look around now and then. A program built with `--unchecked` gave nearly the same numbers: the time goes to the system.

## How it works

What the system says (inotify on Linux, FSEvents on a Mac) is only taken as a hint of where to look. The package knows what each folder held, looks at the names that were hinted at, and tells what is different. So it gives the same answers on both systems and when it compares by itself, it can't be wrong for long, and a queue that overflows only means looking at everything once.

A rename is a name that went and one that came with the same thing behind it: the same number on the disk, made at the same moment.

Calls to C never wait. A process of BinX sleeps until the system has said something, so doing nothing costs nearly nothing. Where the package's C runs in a program of its own (`"c": "isolated"` in your `binx.json`) there is nothing to sleep on, and the process asks every tick instead.

## Limits

- **Linux and macOS.** BinX has no Windows yet.
- **With `"c": "isolated"`** a change is seen up to a tick (20 ms) later, and the asking costs some CPU for as long as the program runs. `tick(1)` makes that one millisecond, and costs more.
- **A Mac doesn't tell everything about files of other users**: for those, `by("polling")`.
- **On a Mac** the system doesn't say who opened, read or closed a file, so those four kinds never come. With `quiet(0)` it may join what happened to one file within a few milliseconds.
- **On Linux each folder takes one of the watches of its user** (`fs.inotify.max_user_watches`), and about 1 KB of the system's memory. When they run out, the message says what to do. A tree isn't told from its top there, and `fanotify`, which could, is for administrators.
- **Writing through memory** (`mmap`) isn't told by either system. It's seen once the file's date changes and the folder is looked at.
- **Another file system mounted in a watched folder** is seen when the folder is looked at again. Network disks are compared, and only what the network's server shows is seen.
- **Two changes that leave the same size and date** look like none where the package compares. `contents()` reads the files.
- **The path that you give is text.** Names in it can be anything.
- **`.git/info/exclude` and git's own settings** are read at the start, and not again. The file for a whole computer (`core.excludesFile`) isn't read.
- **A log that is emptied and filled again with the very same first bytes**, up to where it was read, between two looks: that can't be told from one that nobody touched. And of a log that is rotated twice within a tick (50 ms), the one in the middle is missed, as with `tail -F`. Compressed logs aren't unpacked.
- **A network disk that hangs** holds up the call that asks it, and the other calls of this package with it.

## Tests

`./test.sh` runs them, and every line of the package has to run, on Linux and on a Mac. They watch real folders and wait until something is told, however long that takes, so a busy machine makes them slower and not wrong. A model that knows only what the package tells is compared with the disk after hundreds of random changes: names taken again, folders replaced while they are read, renames in circles. What no system can be made to say on request (a full queue, half of a rename) is pretended.

## License

Apache-2.0: see [LICENSE](LICENSE) and [NOTICE](NOTICE). Contributions are welcome: see [CONTRIBUTING.md](CONTRIBUTING.md).
