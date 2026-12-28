// The same work as speed.bx, with fsnotify and nxadm/tail.
package main

import (
	"fmt"
	"io"
	"io/fs"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"time"

	"github.com/fsnotify/fsnotify"
	"github.com/nxadm/tail"
)

func check(err error) {
	if err != nil {
		panic(err)
	}
}

func main() {
	mode, path := os.Args[1], os.Args[2]
	if mode == "tail" {
		t, err := tail.TailFile(path, tail.Config{Location: &tail.SeekInfo{Whence: io.SeekStart}, Logger: tail.DiscardingLogger})
		check(err)
		lines, bytes := 0, 0
		for line := range t.Lines {
			check(line.Err)
			lines++
			bytes += len(line.Text)
		}
		fmt.Println(lines, bytes)
		return
	}
	from := time.Now()
	w, err := fsnotify.NewBufferedWatcher(65536)
	check(err)
	// It watches one folder at a time.
	check(filepath.WalkDir(path, func(p string, d fs.DirEntry, err error) error {
		if err == nil && d.IsDir() {
			return w.Add(p)
		}
		return err
	}))
	fmt.Println("start", time.Since(from).Microseconds())
	switch mode {
	case "each":
		time.Sleep(500 * time.Millisecond)
		for range 100 {
			from := time.Now()
			f, err := os.OpenFile(os.Args[3], os.O_APPEND|os.O_WRONLY, 0)
			check(err)
			f.WriteString("x")
			f.Close()
			<-w.Events
			fmt.Println(time.Since(from).Microseconds())
			time.Sleep(20 * time.Millisecond)
			for len(w.Events) > 0 {
				<-w.Events
			}
		}
	case "idle":
		n, _ := strconv.Atoi(os.Args[3])
		time.Sleep(time.Duration(n) * time.Second)
	case "burst":
		count, _ := strconv.Atoi(os.Args[3])
		time.Sleep(500 * time.Millisecond)
		begun := time.Now()
		go func() {
			for i := range count {
				check(os.WriteFile(fmt.Sprintf("%s/burst%d", path, i), nil, 0o644))
			}
		}()
		for seen := 0; seen < count; {
			select {
			case e := <-w.Events:
				if e.Has(fsnotify.Create) && strings.Contains(e.Name, "/burst") {
					seen++
				}
			case err := <-w.Errors:
				check(err)
			}
		}
		fmt.Println(time.Since(begun).Microseconds())
	}
}
