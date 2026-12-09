/*
 * Utilities for qemacs.
 *
 * Copyright (c) 2001 Fabrice Bellard.
 * Copyright (c) 2002-2026 Charlie Gordon.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <pwd.h>
#include <unistd.h>

#include "config.h"     /* for CONFIG_WIN32 */
#include "util.h"

int qe_shell_match(const char *str, const char *pattern) {
    /*@API utils
       Test whether a filename or pathname matches a shell-style pattern
       @argument `str` a valid pointer to a string representing a
       filename
       @argument `pattern` a valid pointer to a file pattern using `?`
       and `*` with the classic semantics used by unix shells
       @return non zero if `str` matches `pattern`.
       @note this function is a simplified version of POSIX function
       `fnmatch` defined in header `<fnmatch.h>`
     */
    char c;
    while ((c = *pattern++) != '\0') {
        if (c == '*') {
            if (*pattern == '\0')
                return 1;
            while (*str) {
                if (qe_shell_match(str, pattern))
                    return 1;
                str++;
            }
            return 0;
        } else
        if (c == '?') {
            if (*str++ == '\0')
                return 0;
        } else
        if (c != *str++) {
            return 0;
        }
    }
    return *str == '\0';
}

#define MAX_FILENAME_SIZE    1024       /* Size for a filename buffer */

struct FindFileState {
    char path[MAX_FILENAME_SIZE];
    char dirpath[MAX_FILENAME_SIZE]; /* current dir path */
    char pattern[MAX_FILENAME_SIZE]; /* search pattern */
    const char *bufptr;
    int flags;
    int depth;
    size_t dirlen;
    DIR *dir;
    DIR *parent_dir[FF_DEPTH];
    size_t parent_len[FF_DEPTH];
};

FindFileState *find_file_open(const char *path, const char *pattern, int flags) {
    /*@API utils
       Start a directory enumeration.
       @argument `path` the initial directory for the enumeration.
       @argument `pattern` a file pattern using `?` and `*` with the classic
       semantics used by unix shells
       @argument `flags` a combination of options:
       - `FF_PATH`: the `path` argument is a list of directories
       - `FF_NODIR`: do not match directory names
       - `FF_NOXXDIR`: do not match `.` or `..`
       - `FF_ONLYDIR`: do not match non directories
       - 0 ... 15: maximum subdirectory depth for recursive matching
       @return a pointer to an opaque FindFileState structure.
     */
    FindFileState *s;

    s = qe_mallocz(FindFileState);
    if (s) {
        pstrcpy(s->path, sizeof(s->path), path);
        pstrcpy(s->pattern, sizeof(s->pattern), pattern);
        s->bufptr = s->path;
        s->dir = NULL;
        s->flags = flags;
        if (!s->pattern[strcspn(s->pattern, "*?")])
            s->flags |= FF_NOPAT;
    }
    return s;
}

int find_file_next(FindFileState *s, char *filename, int filename_size) {
    /*@API utils
       Get the next match in a directory enumeration.
       @argument `filename` a valid pointer to an array for the file name.
       @argument `filename_size` the length if the `filename` destination
       array in bytes.
       @return `0` if there is a match, `-1` if no more files match the pattern.
     */
    struct stat st;
    struct dirent *dirent;
    const char *p;

    for (;;) {
        if (!s->dir || (dirent = readdir(s->dir)) == NULL) {
            if (s->dir) {
                closedir(s->dir);
                s->dir = NULL;
            }
            if (s->depth) {
                s->depth--;
                s->dir = s->parent_dir[s->depth];
                s->parent_dir[s->depth] = NULL;
                s->dirlen = s->parent_len[s->depth];
                s->dirpath[s->dirlen] = '\0';
                continue;
            }
            p = s->bufptr;
            if (*p == '\0')
                return -1;
            if (s->flags & FF_PATH)
                p += strcspn(p, ":");
            else
                p += strlen(p);
            pstrncpy(s->dirpath, countof(s->dirpath), s->bufptr, p - s->bufptr);
            if (*p == ':')
                p++;
            s->bufptr = p;
        new_dir:
            s->dirlen = strlen(s->dirpath);
            if (s->flags & FF_NOPAT) {
                append_filename(s->dirpath, countof(s->dirpath), s->pattern);
                if (!stat(s->dirpath, &st)) {
                    if ((S_ISDIR(st.st_mode) && !(s->flags & FF_NODIR))
                    ||  (S_ISREG(st.st_mode) && !(s->flags & FF_ONLYDIR))) {
                        pstrcpy(filename, filename_size, s->dirpath);
                        return 0;
                    }
                }
                s->dirpath[s->dirlen] = '\0';
                if (!(s->flags & FF_DEPTH))
                    continue;
            }
            s->dir = opendir(s->dirpath);
        } else {
            int isdir = 0;
#ifdef __MINT__ // only glibc defines _DIRENT_HAVE_D_TYPE
            // Work around missing d_type
            char tmppath[MAX_FILENAME_SIZE];
            makepath(tmppath, sizeof(tmppath), s->dirpath, dirent->d_name);
            isdir = is_directory(tmppath);
#else
            isdir = (dirent->d_type == DT_DIR);
#endif
            if (isdir) {
                if (*dirent->d_name == '.'
                &&  (strequal(dirent->d_name, ".") || strequal(dirent->d_name, ".."))) {
                    if (s->flags & FF_NOXXDIR)
                        continue;
                } else {
                    if (s->depth < (s->flags & FF_DEPTH)) {
                        s->parent_dir[s->depth] = s->dir;
                        s->parent_len[s->depth] = s->dirlen;
                        s->depth++;
                        s->dir = NULL;
                        append_filename(s->dirpath, countof(s->dirpath), dirent->d_name);
                        goto new_dir;
                    }
                }
                if (s->flags & FF_NODIR)
                    continue;
            } else {
                if (s->flags & FF_ONLYDIR)
                    continue;
            }
            if (s->flags & FF_NOPAT)
                continue;
            if (qe_shell_match(dirent->d_name, s->pattern)) {
                makepath(filename, filename_size, s->dirpath, dirent->d_name);
                return 0;
            }
        }
    }
}

void find_file_close(FindFileState **sp) {
    /*@API utils
       Close a directory enumeration state `FindFileState`.
       @argument `sp` a valid pointer to a `FindFileState` pointer that
       will be closed.
       @note `FindFileState` state structures must be freed to avoid memory
       and resource leakage.
     */
    if (*sp) {
        FindFileState *s = *sp;

        while (s->depth) {
            closedir(s->parent_dir[--s->depth]);
        }
        if (s->dir)
            closedir(s->dir);
        qe_free(sp);
    }
}

int is_directory(const char *path) {
    /*@API utils
       Check if the string pointed to by `path` is the name of a
       directory.
       @argument `path` a valid pointer to a string.
       @return `true` if `path` is the name of a directory, `false` otherwise.
       @note this function uses `stat`, so it will return `true` for
       directories and symbolic links pointing to existing directories.
     */
    struct stat st;
    return (!stat(path, &st) && S_ISDIR(st.st_mode));
}

int is_filepattern(const char *filespec) {
    /*@API utils
       Check if the string pointed to by `filespec` is a file pattern.
       @argument `filespec` a valid pointer to a string.
       @return `true` if `filespec` contains wildcard characters.
       @note this function only recognises `?` and `*` wildcard characters
     */
    // XXX: should also accept character ranges and {} comprehensions
    int pos = strcspn(filespec, "*?");
    return filespec[pos] != '\0';
}

char *get_curdir(char *dest, size_t size) {
    if (!getcwd(dest, size))
        pstrcpy(dest, size, ".");
#ifdef CONFIG_WIN32
    path_win_to_unix(dest);
#endif
    return dest;
}

char *get_homedir(char *dest, size_t size, const char *login) {
    const char *homedir = NULL;

    if (login && *login) {
        struct passwd *pw = getpwnam(login);
        if (pw)
            homedir = pw->pw_dir;
    } else {
        homedir = getenv("HOME");
        if (!homedir) {
            struct passwd *pw = getpwuid(getuid());
            if (pw)
                homedir = pw->pw_dir;
        }
    }
    if (homedir) {
        pstrcpy(dest, size, homedir);
#ifdef CONFIG_WIN32
        path_win_to_unix(dest);
#endif
        return dest;
    }
    return NULL;
}

static void canonicalize_path1(char *buf, int buf_size, const char *path) {
    /* XXX: make it better */
    const char *p;
    char *q, *q1;
    int c, abs_path;
    char file[MAX_FILENAME_SIZE];

    p = path;
    abs_path = (p[0] == '/');
    buf[0] = '\0';
    for (;;) {
        /* extract file */
        q = file;
        for (;;) {
            c = *p;
            if (c == '\0')
                break;
            p++;
            if (c == '/')
                break;
            if ((q - file) < ssizeof(file) - 1)
                *q++ = c;
        }
        *q = '\0';

        if (file[0] == '\0') {
            /* nothing to do */
        } else if (file[0] == '.' && file[1] == '\0') {
            /* nothing to do */
        } else if (file[0] == '.' && file[1] == '.' && file[2] == '\0') {
            /* go up one dir */
            if (buf[0] == '\0') {
                if (!abs_path)
                    goto copy;
            } else {
                /* go to previous directory, if possible */
                q1 = strrchr(buf, '/');
                /* if already going up, cannot do more */
                if (!q1 || (q1[1] == '.' && q1[2] == '.' && q1[3] == '\0'))
                    goto copy;
                else
                    *q1 = '\0';
            }
        } else {
        copy:
            /* add separator if needed */
            if (buf[0] != '\0' || (buf[0] == '\0' && abs_path))
                pstrcat(buf, buf_size, "/");
            pstrcat(buf, buf_size, file);
        }
        if (c == '\0')
            break;
    }

    /* add at least '.' or '/' */
    if (buf[0] == '\0') {
        if (abs_path)
            pstrcat(buf, buf_size, "/");
        else
            pstrcat(buf, buf_size, ".");
    }
}

char *canonicalize_path(char *buf, int buf_size, const char *path) {
    /*@API utils
       Normalize a path, removing redundant `.`, `..` and `/` parts.
       @argument `buf` a pointer to the destination array
       @argument `buf_size` the length of the destination array in bytes
       @argument `path` a valid pointer to a string.
       @note this function accepts drive and protocol specifications.
       @note removing `..` may have adverse side effects if the parent
       directory specified is a symbolic link.
       @note: source can start inside the destination array.
     */
    char tmp[MAX_FILENAME_SIZE];
    char *res = buf;
    size_t prefix;

    if (path >= buf && path < buf + buf_size) {
        /* brute force partial overlapping case */
        pstrcpy(tmp, sizeof tmp, path);
        path = tmp;
    }

    /* check for URL protocol or MSDOS/windows drive */
    prefix = strcspn(path, "/:");
    if (path[prefix] == ':') {
        if (prefix == 2) {
            /* windows drive: we canonicalize only the following path */
            /* XXX: this will not work for non current drives */
            *buf++ = *path++;
            *buf++ = *path++;
            buf_size -= 2;
        } else {
            /* URL: it is already canonical */
            /* XXX: bogus if filename contains ':' before the first `/` */
            /* XXX: bogus for ftp: and file: specifications */
            return pstrcpy(buf, buf_size, path);
        }
    }
    canonicalize_path1(buf, buf_size, path);
    /* return original destination array */
    return res;
}

char *make_user_path(char *buf, int buf_size, const char *path) {
    char homedir[MAX_FILENAME_SIZE];
    /*@API utils
       Reduce a path relative to the user's homedir, using the `~`
       shell syntax.
       @argument `buf` a pointer to the destination array
       @argument `buf_size` the length of the destination array in bytes
       @argument `path` a valid pointer to a string.
       @return a pointer to the destination array.
       @note this function uses the `HOME` environment variable to
       determine the user's home directory
     */
    if (get_homedir(homedir, countof(homedir), NULL)) {
        if (homedir[0] && homedir[1] && buf_size > 1) {
            const char *tail;
            remove_slash(homedir);
            if (strstart(path, homedir, &tail) && (*tail == '/' || *tail == '\0')) {
                *buf = '~';
                pstrcpy(buf + 1, buf_size - 1, tail);
                return buf;
            }
        }
    }
    return pstrcpy(buf, buf_size, path);
}

char *reduce_filename(char *dest, int size, const char *filename)
{
    // XXX: Document this function
    const char *base = get_basename(filename);
    char *dbase, *ext, *p;

    /* Copy path unchanged */
    pstrncpy(dest, size, filename, base - filename);

    /* Strip cvs temp file prefix */
    if (base[0] == '.' && base[1] == '#' && base[2] != '\0')
        base += 2;

    pstrcat(dest, size, base);

    dbase = get_basename_nc(dest);

    /* Strip some numeric extensions (vcs version numbers) */
    for (;;) {
        /* get the last extension */
        ext = get_extension_nc(dbase);
        /* no extension */
        if (*ext != '.')
            break;
        /* keep non numeric extension */
        if (!qe_isdigit(ext[1]))
            break;
        /* keep the last extension */
        if (strchr(dbase, '.') == ext)
            break;
        /* only strip multidigit extensions */
        if (!qe_isdigit(ext[2]))
            break;
        *ext = '\0';
    }

    if (*ext == '.' && *dbase != '.' && (ext - dbase) <= 8) {
        /* This is an old KLUDGE for MS/DOS 8.3 filenames:
           Convert all upper case MS/DOS filenames with extension
           to lower case */
        for (p = dbase; *p; p++) {
            if ((*p & 0x80) || qe_islower(*p))
                break;
        }
        if (!*p && (p - dbase) <= 12) {
            qe_strtolower(dbase, dest + size - dbase, dbase);
        }
    }

    /* Strip backup file suffix or cvs temp file suffix */
    p = dbase + strlen(dbase);
    if (p > dbase + 1 && (p[-1] == '~' || p[-1] == '#'))
        *--p = '\0';

    return dest;
}

char *file_load(const char *filename, int max_size, int *sizep) {
    /*@API utils
       Load a file in memory, return allocated block and size.

       * fail if file cannot be opened for reading,
       * fail if file size is greater or equal to `max_size` (`errno` = `ERANGE`),
       * fail if memory cannot be allocated,
       * otherwise load the file contents into a block of memory,
         null terminate the block and return a pointer to allocated
         memory along with the number of bytes read.
       Error codes are returned in `errno`.
       Memory should be freed with `qe_free()`.
     */
    FILE *fp;
    long length;
    char *buf;

    /* use binary mode so ftell() returns byte offsets */
    fp = fopen(filename, "rb");
    if (!fp)
        return NULL;

    fseek(fp, 0, SEEK_END);
    length = ftell(fp);
    if (length >= max_size) {
        fclose(fp);
        errno = ERANGE;
        return NULL;
    }
    if (!(buf = qe_malloc_array(char, length + 1))) {
        fclose(fp);
        errno = ENOMEM;
        return NULL;
    }

    fseek(fp, 0, SEEK_SET);
    length = fread(buf, 1, length, fp);
    buf[length] = '\0';
    fclose(fp);
    if (sizep)
        *sizep = (int)length;
    return buf;
}

int match_extension(const char *filename, const char *extlist) {
    /*@API utils
       Return `true` iff the filename extension appears in `|` separated
       list pointed to by `extlist`.
     * Initial and final `|` do not match an empty extension, but `||` does.
     * Multiple tacked extensions may appear un extlist eg. `|tar.gz|`
     * Initial dots do not account as extension delimiters.
     * `.` and `..` do not have an empty extension, nor do they match `||`
     */
    const char *base, *p, *q;
    int len;

    if (!extlist)
        return 0;

    base = get_basename(filename);
    while (*base == '.')
        base++;
    len = strlen(base);
    if (len == 0)
        return 0;

    // XXX: need syntax to select case ignore and multiple patterns
    for (p = q = extlist;; p++) {
        int c = *p;
        if (c == '|' || c == '\0') {
            int len1 = p - q;
            if (len1 != 0 || (q != extlist && c != '\0')) {
                if (len > len1 && base[len - len1 - 1] == '.'
                &&  !qe_memicmp(base + (len - len1), q, len1)) {
                    return 1;
                }
            }
            if (c == '\0')
                break;
            q = p + 1;
        }
    }
    return 0;
}

int match_filename(const char *filename, const char *namespec) {
    /*@API utils
       Return `true` iff the filename appears in `|` separated
       list pointed to by `namespec`.
     * Initial and final `|` are ignored as well as `||`.
     */
    const char *base, *p, *q;
    int len;

    if (!namespec)
        return 0;

    base = get_basename(filename);
    len = strlen(base);
    if (len == 0)
        return 0;

    // XXX: need syntax to select case ignore and multiple patterns
    for (p = q = namespec;; p++) {
        int c = *p;
        if (c == '|' || c == '\0') {
            int len1 = p - q;
            if (len1 != 0) {
                // XXX: accept trailing `*` or richer regex
                if (len == len1 && !qe_memicmp(base, q, len1))
                    return 1;
            }
            if (c == '\0')
                break;
            q = p + 1;
        }
    }
    return 0;
}

int match_shell_handler(const char *p, const char *list) {
    /*@API utils
       Return `true` iff the command name invoked by the `#!` line pointed to by `p`
       matches one of the commands in `|` separated list pointed to by `list`.
     * both `#!/bin/perl` and `#!/bin/env perl` styles match list `"perl"`
     */
    const char *base;

    if (!list)
        return 0;

    if (p[0] == '#' && p[1] == '!') {
        for (p += 2; qe_isblank(*p); p++)
            continue;
        for (base = p; *p && !qe_isspace(*p); p++) {
            if (*p == '/')
                base = p + 1;
        }
        if (memfind(list, base, p - base))
            return 1;
        if (p - base == 3 && !memcmp(base, "env", 3)) {
            while (*p && *p != '\n') {
                for (; qe_isblank(*p); p++)
                    continue;
                base = p;
                for (; *p && !qe_isspace(*p); p++)
                    continue;
                if (*base != '-')
                    return memfind(list, base, p - base);
            }
        }
    }
    return 0;
}

int remove_slash(char *buf) {
    /*@API utils
       Remove the trailing slash from path, except for / directory.
       @return the updated path length.
     */
    // XXX: should we handle protocol prefixes specifically?
    int len = strlen(buf);
    if (len > 1 && buf[len - 1] == '/') {
        buf[--len] = '\0';
    }
    return len;
}

int append_slash(char *buf, int buf_size) {
    /*@API utils
       Append a trailing slash to a path if none there already.
       @return the updated path length.
       @note: truncation cannot be detected reliably
     */
    int len = strnlen(buf, buf_size);
    if (len > 0 && buf[len - 1] != '/' && len + 1 < buf_size) {
        buf[len++] = '/';
        buf[len] = '\0';
    }
    return len;
}

char *append_filename(char *buf, int buf_size, const char *filename) {
    /*@API utils
       Append a filename to a path with a path separator if needed.
       @return the updated path length.
       @note: truncation cannot be detected reliably
     */
    append_slash(buf, buf_size);
    return pstrcat(buf, buf_size, filename);
}

char *makepath(char *buf, int buf_size, const char *path, const char *filename) {
    /*@API utils
       Construct a path from a directory name and a filename into the
       array pointed to by `buf` of length `buf_size` bytes.
       @return a pointer to the destination array.
       @note: truncation cannot be detected reliably
     */
    if (buf != path)
        pstrcpy(buf, buf_size, path);
    return append_filename(buf, buf_size, filename);
}

void splitpath(char *dirname, int dirname_size,
               char *filename, int filename_size, const char *pathname)
{
    /*@API utils
       Split the path pointed to by `pathname` into a directory part and a
       filename part.
       @note `dirname` will receive an empty string if `pathname` contains
       just a filename.
     */
    size_t offset = get_basename_offset(pathname);
    if (dirname)
        pstrncpy(dirname, dirname_size, pathname, offset);
    if (filename)
        pstrcpy(filename, filename_size, pathname + offset);
}

/*---------------- Character classification functions ----------------*/

unsigned char const qe_digit_value__[128] = {
#define REPEAT16(x)  x,x,x,x,x,x,x,x,x,x,x,x,x,x,x,x
    REPEAT16(255), REPEAT16(255), REPEAT16(255),
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 255, 255, 255, 255, 255, 255,
    255, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24,
    25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 255, 255, 255, 255, 255,
    255, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24,
    25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 255, 255, 255, 255, 255,
};

int qe_skip_spaces(const char **pp) {
    /*@API utils
       Skip white space at the beginning of the string pointed to by `*pp`.
       @argument `pp` the address of a valid string pointer. The pointer will
       be updated to point after any initial white space.
       @return the character value after the white space as an `unsigned char`.
     */
    const char *p;
    unsigned char c;

    p = *pp;
    while (qe_isspace(c = *p))
        p++;
    *pp = p;
    return c;
}

int qe_strcollate(const char *s1, const char *s2) {
    /*@API utils
       Compare 2 strings using special rules:
     * use lexicographical order
     * collate sequences of digits in numerical order.
     * push `*` at the end.
     * '/' compares lower than `\0`.
     */
    int last, c1, c2, res, flags;

    last = '\0';
    for (;;) {
        c1 = (unsigned char)*s1++;
        c2 = (unsigned char)*s2++;
        if (c1 == c2) {
            last = c1;
            if (c1 == '\0')
                return 0;
        } else {
            break;
        }
    }
    if (c1 == '/')
        res = (c2 == '\0') ? 1 : -1;
    else
    if (c2 == '/')
        res = (c1 == '\0') ? -1 : 1;
    else
    if (c1 == '*')
        res = 1;
    else
    if (c2 == '*')
        res = -1;
    else
        res = (c1 < c2) ? -1 : 1;

    for (;;) {
        flags = qe_isdigit(c1) * 2 + qe_isdigit(c2);
        if (flags == 3) {
            last = c1;
            c1 = (unsigned char)*s1++;
            c2 = (unsigned char)*s2++;
        } else {
            break;
        }
    }
    if (!qe_isdigit(last) || flags == 0)
        return res;
    return (flags == 1) ? -1 : 1;
}

/* CG: need a local version of strcasecmp: qe_strcasecmp() */

int qe_strtobool(const char *s, int def) {
    /*@API utils
       Determine the boolean value of a response string.
       @argument `s` a possibly null pointer to a string,
       @argument `def` the default value if `s` is null or an empty string,
       @return `true` for `y`, `yes`, `t`, `true` and `1`, case independenty,
       return `false` for other non empty contents and return the default
       value `def` otherwise.
     */
    if (s && *s) {
        return strxfind("1|y|yes|t|true", s) ? 1 : 0;
    } else {
        return def;
    }
}

void qe_strtolower(char *buf, int size, const char *str) {
    /*@API utils
       Convert an ASCII string to lowercase using `qe_tolower7` for
       each byte.
       @argument `buf` a valid pointer to a destination char array.
       @argument `size` the length of the destination array in bytes,
       @argument `str` a valid pointer to a string to convert.
       @note this version only handles ASCII.
     */
    // XXX: Should have a UTF-8 version that handles Unicode case conversion.
    // XXX: should return int, length of converted string?
    unsigned char c;

    if (size > 0) {
        while ((c = *str++) != '\0' && size > 1) {
            *buf++ = qe_tolower(c);
            size--;
        }
        *buf = '\0';
    }
}

int qe_haslower(const char *str) {
    /*@API utils
       Check if a C string contains has ASCII lowercase letters.
       @argument `str` a valid pointer to a C string
       @return a boolean value, non zero if and only if the string contains
       ASCII lowercase letters.
     */
    while (*str) {
        if (qe_islower((unsigned char)*str++))
            return 1;
    }
    return 0;
}

int memfind(const char *list, const char *s, int len) {
    /*@API utils.string
       Find a string fragment in a list of words separated by `|`.
       An initial or trailing `|` do not match the empty string, but `||` does.
       @argument `list` a string of words separated by `|` characters.
       @argument `s` a valid string pointer.
       @argument `len` the number of bytes to consider in `s`.
       @return 1 if there is a match, 0 otherwise.
     */
    const char *q = list, *start;
    int i, j;

    if (q) {
        if (!len) {
            /* match the empty string against || only */
            while (*q) {
                if (*q++ == '|' && *q == '|')
                    return 1;
            }
        } else {
            while (*q) {
                for (start = q, i = 0; *q && *q++ != '|'; i++)
                    continue;
                if (i == len) {
                    for (j = 0; j < i && start[j] == s[j]; j++)
                        continue;
                    if (j == i)
                        return 1;
                }
            }
        }
    }
    return 0;
}

int strfind(const char *keytable, const char *str) {
    /*@API utils.string
       Find a string in a list of words separated by `|`.
       An initial or trailing `|` do not match the empty string, but `||` does.
       @argument `list` a string of words separated by `|` characters.
       @argument `str` a valid string pointer.
       @return 1 if there is a match, 0 otherwise.
     */
    return memfind(keytable, str, strlen(str));
}

int strxfind(const char *list, const char *s) {
    /*@API utils.string
       Find a string in a list of words separated by `|`, ignoring case
       for ASCII and skipping `-` , `_` and spaces.
       An initial or trailing `|` do not match the empty string, but `||` does.
       @argument `list` a string of words separated by `|` characters.
       @argument `s` a valid string pointer for the string to search.
       @return 1 if there is a match, 0 otherwise.
       @note: this function only handles case insensitive matching for ASCII.
     */
    const u8 *p, *q;
    u8 c1, c2;

    q = (const u8*)list;
    if (!q)
        return 0;

    if (*s == '\0') {
        /* special case the empty string: must match || in list */
        while (*q) {
            if (q[0] == '|' && q[1] == '|')
                return 1;
            q++;
        }
        return 0;
    } else {
    scan:
        p = (const u8*)s;
        for (;;) {
            do {
                c1 = qe_toupper(*p++);
            } while (c1 == '-' || c1 == '_' || c1 == ' ');
            do {
                c2 = qe_toupper(*q++);
            } while (c2 == '-' || c2 == '_' || c2 == ' ');
            if (c1 == '\0') {
                if (c2 == '\0' || c2 == '|')
                    return 1;
                goto skip;
            }
            if (c1 != c2) {
                for (;;) {
                    if (c2 == '|')
                        goto scan;

                    if (c2 == '\0')
                        return 0;
                skip:
                    c2 = *q++;
                }
            }
        }
    }
}

const char *strmem(const char *str, const void *mem, int size) {
    /*@API utils.string
       Find a chunk of characters inside a string.
       @argument `str` a valid string pointer in which to search for matches.
       @argument `mem` a pointer to a chunk of bytes to search.
       @argument `size` the length in bytes of the chuck to search.
       @return a pointer to the first character of the match if found,
       `NULL` otherwise.
     */
    char c;
    int len;
    const char *p, *str_max, *p1 = mem;

    if (size <= 0)
        return (size < 0) ? NULL : str;

    size--;
    c = *p1++;
    if (!c) {
        /* cannot find chunk with embedded nuls */
        return NULL;
    }

    // XXX: problem if match is a suffix
    len = strlen(str);
    if (size >= len)
        return NULL;

    str_max = str + len - size;
    for (p = str; p < str_max; p++) {
        if (*p == c && !memcmp(p + 1, p1, size))
            return p;
    }
    return NULL;
}

const void *memstr(const void *buf, int size, const char *str) {
    /*@API utils.string
       Find a string in a chunk of memory.
       @argument `buf` a valid pointer to the block of memory in which to
       search for matches.
       @argument `size` the length in bytes of the memory block.
       @argument `str` a valid string pointer for the string to search.
       @return a pointer to the first character of the match if found,
       `NULL` otherwise.
     */
    u8 c;
    int len;
    const u8 *p, *buf_max;

    c = *str++;
    if (!c) {
        /* empty string matches start of buffer */
        return buf;
    }

    // XXX: problem if match is a suffix
    len = strlen(str);
    if (len >= size)
        return NULL;

    buf_max = (const u8*)buf + size - len;
    for (p = buf; p < buf_max; p++) {
        if (*p == c && !memcmp(p + 1, str, len))
            return p;
    }
    return NULL;
}

int qe_memicmp(const void *p1, const void *p2, size_t count) {
    /*@API utils.string
       Perform a case independent comparison of blocks of memory.
       @argument `p1` a valid pointer to the first block.
       @argument `p2` a valid pointer to the second block.
       @argument `count` the length in bytes of the blocks to compare.
       @return `0` is the blocks compare equal, ignoring case,
       @return a negative value if the first block compares below the second,
       @return a positive value if the first block compares above the second.
       @note this version only handles ASCII.
     */
    const u8 *s1 = (const u8 *)p1;
    const u8 *s2 = (const u8 *)p2;

    for (; count-- > 0; s1++, s2++) {
        if (*s1 != *s2) {
            u8 c1 = qe_toupper(*s1);
            u8 c2 = qe_toupper(*s2);
            if (c1 != c2)
                return (c2 < c1) - (c1 < c2);
        }
    }
    return 0;
}

const char *qe_stristr(const char *s1, const char *s2) {
    /*@API utils.string
       Find an ASCII string in another ASCII string, ignoring case.
       @argument `s1` a valid pointer to the string in which to
       search for matches.
       @argument `s2` a valid string pointer for the string to search.
       @return a pointer to the first character of the match if found,
       `NULL` otherwise.
       @note this version only handles ASCII.
     */
    u8 c, c1, c2;
    int len;

    len = strlen(s2);
    if (!len)
        return s1;

    c = *s2++;
    len--;
    c1 = qe_toupper(c);
    c2 = qe_tolower(c);

    while ((c = *s1++) != '\0') {
        if (c == c1 || c == c2) {
            // XXX: not strictly correct as s2 might be shorter than len
            if (!qe_memicmp(s1, s2, len))
                return s1 - 1;
        }
    }
    return NULL;
}

int stristart(const char *str, const char *val, const char **ptr) {
    /*@API utils.string
       Test if `val` is a prefix of `str` (case independent for ASCII).
       If there is a match, a pointer to the next character after the
       match in `str` is stored into `ptr` provided `ptr` is not null.
       @param `str` valid string pointer,
       @param `val` valid string pointer to the prefix to test,
       @param `ptr` a possibly null pointer to a `const char *` to set
       to point after the prefix in `str` in there is a match.
       @return `true` if there is a match, `false` otherwise.
     */
    const char *p, *q;

    p = str;
    q = val;
    while (*q != '\0') {
        if (qe_toupper((u8)*p) != qe_toupper((u8)*q)) {
            return 0;
        }
        p++;
        q++;
    }
    if (ptr)
        *ptr = p;
    return 1;
}

int strxstart(const char *str, const char *val, const char **ptr) {
    /*@API utils.string
       Test if `val` is a prefix of `str` (case independent for ASCII
       and ignoring `-`, `_` and spaces).  If there is a match, a pointer
       to the next character after the match in `str` is stored into `ptr`,
       provided `ptr` is not null.
       @param `str` valid string pointer,
       @param `val` valid string pointer to the prefix to test,
       @param `ptr` a possibly null pointer to a `const char *` to set
       to point after the prefix in `str` in there is a match.
       @return `true` if there is a match, `false` otherwise.
     */
    const char *p, *q;
    p = str;
    q = val;
    while (*q != '\0') {
        if (qe_toupper((u8)*p) != qe_toupper((u8)*q)) {
            if (*q == '-' || *q == '_' || *q == ' ') {
                q++;
                continue;
            }
            if (*p == '-' || *p == '_' || *p == ' ') {
                p++;
                continue;
            }
            return 0;
        }
        p++;
        q++;
    }
    if (ptr)
        *ptr = p;
    return 1;
}

int strxcmp(const char *str1, const char *str2) {
    /*@API utils.string
       Compare strings case independently (for ASCII), also ignoring
       spaces, dashes and underscores.
       @param `str1` a valid string pointer for the left operand.
       @param `str2` a valid string pointer for the right operand.
       @return a negative, 0 or positive value reflecting the sign
       of `str1 <=> str2`
     */
    for (;;) {
        u8 c1 = *str1;
        u8 c2 = *str2;
        int d = qe_toupper(c1) - qe_toupper(c2);
        if (d) {
            if (c2 == '-' || c2 == '_' || c2 == ' ') {
                str2++;
                continue;
            }
            if (c1 == '-' || c1 == '_' || c1 == ' ') {
                str1++;
                continue;
            }
            return d < 0 ? -1 : +1;
        }
        if (!c1)
            break;
        str1++;
        str2++;
    }
    return 0;
}

int strmatchword(const char *str, const char *val, const char **ptr) {
    /*@API utils.string
       Check if `val` is a word prefix of `str`. In this case, return
       `true` and store a pointer to the first character after the prefix
       in `str` into `ptr` provided `ptr` is not a null pointer.

       If `val` is not a word prefix of `str`, return `false` and leave `*ptr`
       unchanged.

       @param `str` a valid string pointer.
       @param `val` a valid string pointer for the prefix to test.
       @param `ptr` updated with a pointer past the prefix in `str` if found.
       @return `true` if there is a match, `false` otherwise.
     */
    if (strstart(str, val, &str) && !qe_isword((u8)*str)) {
        if (ptr)
            *ptr = str;
        return 1;
    }
    return 0;
}

int strmatch_pat(const char *str, const char *pat, int start) {
    /*@API utils.string
       Check if the pattern `pat` matches `str` or a prefix of `str`.
       Patterns use only `*` as a wildcard, to match any sequence of
       characters.
       @param `str` a valid string pointer.
       @param `pat` a valid string pointer for the pattern to test.
       @param `start` a non zero integer if the function should return
       `1` for a partial match at the start of `str.
       @return `1` if there is a match, `0` otherwise.
     */
    u8 c1, c2;
    while (*pat) {
        c1 = *pat++;
        if (c1 == '*') {
            c1 = *pat++;
            if (c1 == '\0')
                return 1;
            while ((c2 = *str++) != '\0') {
                if (c1 == c2 && strmatch_pat(str, pat, start))
                    return 1;
            }
            return 0;
        } else {
            c2 = *str++;
            if (c1 != c2)
                return 0;
        }
    }
    return start || *str == '\0';
}

int utf8_strimatch_pat(const char *str, const char *pat, int start) {
    /*@API utils.string
       Check if the pattern `pat` matches `str` or a prefix of `str`,
       using a case insensitive comparison.  Patterns use only `*` as
       a wildcard, to match any sequence of characters.
       Accents are also ignored by this function.
       @param `str` a valid string pointer.
       @param `pat` a valid string pointer for the pattern to test.
       @param `start` a non zero integer if the function should return
       `1` for a partial match at the start of `str.
       @return `1` if there is a match, `0` otherwise.
     */
    char32_t c1, c2;
    while (*pat) {
        c1 = *pat++;
        if (c1 & 0x80) {
            pat--;
            do {
                c1 = utf8_decode(&pat);
            } while (qe_isaccent(c1));
            c1 = qe_unaccent(c1);
        }
        if (c1 == '*') {
            c1 = *pat++;
            if (c1 & 0x80) {
                pat--;
                do {
                    c1 = utf8_decode(&pat);
                } while (qe_isaccent(c1));
                c1 = qe_unaccent(c1);
            }
            if (c1 == '\0')
                return 1;
            while ((c2 = *str++) != '\0') {
                if (c2 & 0x80) {
                    str--;
                    do {
                        c2 = utf8_decode(&str);
                    } while (qe_isaccent(c2));
                    c2 = qe_unaccent(c2);
                }
                if ((c1 == c2 || qe_wtoupper(c1) == qe_wtoupper(c2))
                &&  utf8_strimatch_pat(str, pat, start))
                    return 1;
            }
            return 0;
        } else {
            c2 = *str++;
            if (c2 & 0x80) {
                str--;
                do {
                    c2 = utf8_decode(&str);
                } while (qe_isaccent(c2));
                c2 = qe_unaccent(c2);
            }
            if (c1 != c2 && qe_wtoupper(c1) != qe_wtoupper(c2))
                return 0;
        }
    }
    return start || *str == '\0';
}

/* used in libqhtml */
int get_str(const char **pp, char *buf, int buf_size, const char *stop) {
    /*@API utils.string
       Get a token from a string, stop on a set of characters and white-space.
       Skip spaces before and after the token. Return the token length.

       @param `pp` the address of a valid pointer to the current position
       in the source string
       @param `buf` a pointer to a destination array.
       @param `buf_size` the length of the destination array.
       @param `stop` a valid string pointer containing separator characters.
       @return the length of the token stored into buf.
       @note: token truncation cannot be easily detected.
     */
    const char *p;
    int i;

    qe_skip_spaces(pp);
    p = *pp;
    for (i = 0;;) {
        u8 c = *p;
        /* Stop on spaces and eat them */
        if (qe_isspace(c) || strchr(stop, c))
            break;
        if (i + 1 < buf_size)
            buf[i++] = c;
        p++;
    }
    if (i < buf_size)
        buf[i] = '\0';
    *pp = p;
    qe_skip_spaces(pp);
    return i;
}

/*---------------- Simple regexp matching ----------------*/

static int sreg_quant(const char *re, int *min, int *max, const char **rep) {
    switch (*re) {
    case '?':
        *min = 0;
        *max = 1;
        *rep = re + 1;
        return TRUE;
    case '*':
        *min = 0;
        /* FALLTHROUGH */
    case '+':
        *max = INT_MAX;
        *rep = re + 1;
        return TRUE;
    case '{':
        *min = 0;
        re++;
        while (*re >= '0' && *re <= '9')
            *min = *min * 10 + (*re++ - '0');
        *max = *min;
        if (*re == ',') {
            *max = INT_MAX;
            re++;
            if (*re != '}') {
                *max = 0;
                while (*re >= '0' && *re <= '9')
                    *max = *max * 10 + (*re++ - '0');
            }
        }
        re += (*re == '}');
        *rep = re;
        return TRUE;
    default:
        return FALSE;
    }
}

static const char *sreg_skip_class(const char *p) {
    /* skip past a character class */
    p += *p == '^';
    p += *p == ']';
    while (*p != '\0' && *p++ != ']')
        continue;
    return p;
}

static const char *sreg_skip(const char *p, int iter) {
    /* skip past en enumeration */
    int level = 0;
    while (*p != '\0') {
        u8 c = *p++;
        if (c == '(') {
            level++;
        } else
        if (c == '|') {
            if (level == 0 && iter)
                return p;
        } else
        if (c == ')') {
            if (level-- == 0) {
                /* Return null pointer at end of enumeration if iterating
                 * otherwise return pointer past the ')'
                 */
                break;
            }
        } else
        if (c == '[') {
            p = sreg_skip_class(p);
        }
    }
    return iter ? NULL : p;
}

static const char *sreg_match_class(const char *p, const char *re, const char *end) {
    // FIXME: support \d... and named character classes
    int not = *re == '^';
    u8 c, c1, c2;
    re += not;
    c = *p++;
    while (re < end) {
        c2 = c1 = *re++;
        if (*re == '-' && re + 1 < end) {
            re++;
            c2 = *re++;
        }
        if (c >= c1 && c <= c2)
            return p;
    }
    return NULL;
}

static const char *sreg_part(const char *re, const char *p);

static const char *sreg_alt(const char *start, int i, int min, int max,
                                   const char *next, const char *p)
{
    const char *q;
    const char *re = start;
    const char *pmax = NULL;

    if (i >= min && i <= max) {
        if ((q = sreg_part(next, p)) != NULL) {
            if (!pmax || q > pmax)
                pmax = q;
        }
    }
    if (i <= max) {
        while (re != NULL) {
            if ((q = sreg_part(re, p)) != NULL
            &&  (q = sreg_alt(start, i + 1, min, max, next, q)) != NULL) {
                if (!pmax || q > pmax)
                    pmax = q;
            }
            re = sreg_skip(re, 1);
        }
    }
    return pmax;
}

static const char *sreg_part(const char *re, const char *p) {
    char c1;
    const char *q;
    const char *pmax;
    const char *start;
    const char *end;
    int i, min, max;

    for (;;) {
        switch (c1 = *re++) {
        case '\0':
        case '|':
        case ')':
            return p;
        case '$':
            return *p == '\0' ? p : NULL;
        case '(':
            min = max = 1;
            start = re;
            re = sreg_skip(re, 0);
            sreg_quant(re, &min, &max, &re);
            return sreg_alt(start, 0, min, max, re, p);
        case '.':
            if (!sreg_quant(re, &min, &max, &re)) {
                if (*p++ == '\0')
                    return NULL;
                break;
            }
            for (i = 0; i < min; i++) {
                if (*p++ == '\0')
                    return NULL;
            }
            pmax = NULL;
            for (; i <= max; i++) {
                if ((q = sreg_part(re, p)) != NULL) {
                    if (!pmax || q > pmax)
                        pmax = q;
                }
                if (*p++ != c1)
                    break;
            }
            return pmax;
        case '[':
            start = re;
            end = re = sreg_skip_class(re);
            if (!sreg_quant(re, &min, &max, &re)) {
                if ((p = sreg_match_class(p, start, end)) == NULL)
                    return NULL;
                break;
            }
            for (i = 0; i < min; i++) {
                if ((p = sreg_match_class(p, start, end)) == NULL)
                    return NULL;
            }
            pmax = NULL;
            for (; i <= max; i++) {
                if ((q = sreg_part(re, p)) != NULL) {
                    if (!pmax || q > pmax)
                        pmax = q;
                }
                if ((p = sreg_match_class(p, start, end)) == NULL)
                    break;
            }
            return pmax;
        default:
            if (!sreg_quant(re, &min, &max, &re)) {
                if (*p++ != c1)
                    return NULL;
                break;
            }
            for (i = 0; i < min; i++) {
                if (*p++ != c1)
                    return NULL;
            }
            pmax = NULL;
            for (; i <= max; i++) {
                if ((q = sreg_part(re, p)) != NULL) {
                    if (!pmax || q > pmax)
                        pmax = q;
                }
                if (*p++ != c1)
                    break;
            }
            return pmax;
        }
    }
}

const char *sreg_match(const char *re, const char *str, int exact) {
    /*@API utils.string
       Check if the simple regexp pattern `pat` matches `str` or a prefix of `str`.
       Simple regexp patterns use a subset of POSIX regexp:
       - only simple character classes, no escape sequences
       - no assertions (except $), no backreferences
       - recursive groups always generate maximal matches
       @param `re` a valid string pointer for the regexp source.
       @param `str` a valid string pointer.
       @return a pointer to the end of the match or NULL on mismatch.
     */
    const char *p = sreg_alt(re, 0, 1, 1, "", str);
    return (p && exact && *p != '\0') ? NULL : p;
}

/*---- Unicode string functions: null terminated arrays of code points ----*/

int utf8_prefix_len(const char *str1, const char *str2) {
    /*@API utils
       Return the length in bytes of an intial common prefix of `str1` and `str2`.

       @param `str1` must be a valid UTF-8 string pointer.
       @param `str2` must be a valid UTF-8 string pointer.
     */
    const char *start = str1;

    while (*str1 && *str1 == *str2) {
        if (*str1 & *str2 & 0x80) {
            const char *p = str1;
            if (utf8_decode(&p) != utf8_decode(&str2))
                break;
            str1 = p;
        } else {
            str1++;
            str2++;
        }
    }
    return str1 - start;
}

int ustrstart(const char32_t *str0, const char *val, int *lenp) {
    /*@API utils
       Test if `val` is a prefix of `str0`.

       If `val` is a prefix of `str`, the length of the prefix is stored into
       `*lenp`, provided `lenp` is not a null pointer, and return `1`.

       If `val` is not a prefix of `str`, return `0` and leave `*lenp`
       unchanged.

       @param `str0` input string, must be a valid pointer to a null terminated code point array.
       @param `val` prefix string, must be a valid string pointer.
       @param `lenp` updated with the length of the prefix if found.
       @return `true` if there is a match, `false` otherwise.
     */
    const char32_t *str = str0;

    for (; *val != '\0'; val++, str++) {
        /* assuming val is ASCII or Latin1 */
        if (*str != (u8)*val)
            return 0;
    }
    if (lenp)
        *lenp = str - str0;
    return 1;
}

const char32_t *ustrstr(const char32_t *str, const char *val) {
    /*@API utils
       Find a string of characters inside a string of code points.
       @argument `str` a valid wide string pointer in which to search for matches.
       @argument `val` a valid string pointer to a subtring to search for.
       @return a pointer to the first code point of the match if found,
       `NULL` otherwise.
     */
    char32_t c = val[0];

    for (; *str != '\0'; str++) {
        if (*str == c && ustrstart(str, val, NULL))
            return str;
    }
    return NULL;
}

int ustristart(const char32_t *str0, const char *val, int *lenp) {
    /*@API utils
       Test if `val` is a prefix of `str0`. Comparison is perform ignoring case.

       If `val` is a prefix of `str`, the length of the prefix is stored into
       `*lenp`, provided `lenp` is not a null pointer, and return `1`.

       If `val` is not a prefix of `str`, return `0` and leave `*lenp`
       unchanged.

       @param `str0` input string, must be a valid pointer to a null terminated code point array.
       @param `val` prefix string, must be a valid string pointer.
       @param `lenp` updated with the length of the prefix if found.
       @return `true` if there is a match, `false` otherwise.
       @note: val is assumed to be contain ASCII only.
     */
    const char32_t *str = str0;

    for (; *val != '\0'; val++, str++) {
        /* assuming val is ASCII or Latin1 */
        if (qe_toupper(*str) != qe_toupper((u8)*val))
            return 0;
    }
    if (lenp)
        *lenp = str - str0;
    return 1;
}

const char32_t *ustristr(const char32_t *str, const char *val) {
    /*@API utils
       Find a string of characters inside a string of code points ignoring case.
       @argument `str` a valid wide string pointer in which to search for matches.
       @argument `val` a valid string pointer to a subtring to search for.
       @return a pointer to the first code point of the match if found,
       `NULL` otherwise.
       @note: val is assumed to be contain ASCII only.
     */
    char32_t c = qe_toupper((u8)val[0]);

    for (; *str != '\0'; str++) {
        if (qe_toupper(*str) == c && ustristart(str, val, NULL))
            return str;
    }
    return NULL;
}

int umemcmp(const char32_t *s1, const char32_t *s2, size_t count) {
    /*@API utils
       Compare two blocks of code points and return an integer indicative of
       their relative order.
       @argument `s1` a valid wide string pointer.
       @argument `s2` a valid wide string pointer.
       @argument `count` the maximum number of code points to compare.
       @return `0` if the strings compare equal, a negative value if `s1` is
       lexicographically before `s2` and a positive number otherwise.
     */
    for (; count-- > 0; s1++, s2++) {
        if (*s1 != *s2) {
            return *s1 < *s2 ? -1 : 1;
        }
    }
    return 0;
}

int cp_skip_blanks(const char32_t *str, int i, int n) {
    /*@API utils
       Skip blank codepoints.
       @argument `str` a valid pointer to an array of codepoints
       @argument `i` the index to the next codepoint
       @argument `n` the length of the codepoint array
       @return the index to the next non blank codepoint or `n` if none are found.
     */
    while (i < n && qe_isblank(str[i]))
        i++;
    return i;
}

int ustr_get_identifier(char *dest, int size, char32_t c,
                        const char32_t *str, int i, int n)
{
    /*@API utils
       Extract an ASCII identifier from a wide string into a char array.
       @argument `dest` a valid pointer to a destination array.
       @argument `size` the length of the destination array.
       @argument `c` the first codepoint to copy.
       @argument `str` a valid wide string pointer.
       @argument `i` the offset of the first codepoint to copy.
       @argument `n` the offset to the end of the wide string.
       @return the length of the identifier present in the source string.
       @note: the return value can be larger than the destination array length.
       In this case, the destination array contains a truncated string, null
       terminated unless `size <= 0`.
     */
    int pos = 0, j;

    for (j = i;; j++) {
        if (pos + 1 < size) {
            /* c is assumed to be an ASCII character */
            dest[pos++] = (char)c;
        }
        if (j >= n)
            break;
        c = str[j];
        if (!qe_isalnum_(c))
            break;
    }
    if (pos < size) {
        dest[pos] = '\0';
    }
    return j - i;
}

int ustr_get_identifier_x(char *dest, int size, char32_t c,
                          const char32_t *str, int i, int n, char32_t c1)
{
    /*@API utils
       Extract an ASCII identifier from a wide string into a char array.
       @argument `dest` a valid pointer to a destination array.
       @argument `size` the length of the destination array.
       @argument `c` the first codepoint to copy.
       @argument `str` a valid wide string pointer.
       @argument `i` the offset of the first codepoint to copy.
       @argument `n` the offset to the end of the wide string.
       @argument `c1` a codepoint value to match in addition to `isalnum_`
       @return the length of the identifier present in the source string.
       @note: the return value can be larger than the destination array length.
       In this case, the destination array contains a truncated string, null
       terminated unless `size <= 0`.
     */
    int pos = 0, j;

    for (j = i;; j++) {
        if (pos + 1 < size) {
            /* c is assumed to be an ASCII character */
            dest[pos++] = (char)c;
        }
        if (j >= n)
            break;
        c = str[j];
        if (!qe_isalnum_(c) && c != c1)
            break;
    }
    if (pos < size) {
        dest[pos] = '\0';
    }
    return j - i;
}

int ustr_get_identifier_lc(char *dest, int size, char32_t c,
                           const char32_t *str, int i, int n)
{
    /*@API utils
       Extract an ASCII identifier from a wide string into a char array and
       convert it to lowercase.
       @argument `dest` a valid pointer to a destination array.
       @argument `size` the length of the destination array.
       @argument `c` the first code point to copy.
       @argument `str` a valid wide string pointer.
       @argument `i` the offset of the first code point to copy.
       @argument `n` the offset to the end of the wide string.
       @return the length of the identifier present in the source string.
       @note: the return value can be larger than the destination array length.
       In this case, the destination array contains a truncated string, null
       terminated unless `size <= 0`.
     */
    int pos = 0, j;

    for (j = i;; j++) {
        if (pos + 1 < size) {
            /* c is assumed to be an ASCII character */
            dest[pos++] = (char)qe_tolower(c);
        }
        if (j >= n)
            break;
        c = str[j];
        if (!qe_isalnum_(c))
            break;
    }
    if (pos < size) {
        dest[pos] = '\0';
    }
    return j - i;
}

int utf8_get_word(char *dest, int size, char32_t c,
                  const char32_t *str, int i, int n)
{
    /*@API utils
       Extract a word from a wide string into a char array.
       Non ASCII code points are UTF-8 encoded.
       @argument `dest` a valid pointer to a destination array.
       @argument `size` the length of the destination array.
       @argument `c` the first code point to copy.
       @argument `str` a valid wide string pointer.
       @argument `i` the offset of the first code point to copy.
       @argument `n` the offset to the end of the wide string.
       @return the length of the identifier present in the source string.
       @note: the return value can be larger than the destination array length.
       In this case, the destination array contains a truncated string, null
       terminated unless `size <= 0`.
     */
    buf_t outbuf, *out;
    int j;

    out = buf_init(&outbuf, dest, size);

    buf_putc_utf8(out, c);
    for (j = i; j < n; j++) {
        c = str[j];
        if (!qe_isword(c))
            break;
        buf_putc_utf8(out, c);
    }
    return j - i;
}

int ustr_match_str(const char32_t *str, const char *p, int *lenp) {
    /*@API utils
       Match an ASCII string in a wide string.
       @argument `str` a valid wide string pointer.
       @argument `p` a valid string pointer.
       @argument `lenp` a pointer to store the length if matched.
       @return a boolean success value.
       @note: the string is assumed to contain only ASCII characters.
     */
    int i;
    for (i = 0; p[i]; i++) {
        if (str[i] != (u8)p[i])
            return 0;
    }
    if (lenp)
        *lenp = i;
    return 1;
}

int ustr_match_keyword(const char32_t *str, const char *keyword, int *lenp) {
    /*@API utils
       Match a keyword in a wide string.
       @argument `str` a valid wide string pointer.
       @argument `keyword` a valid string pointer.
       @argument `lenp` a pointer to store the length if matched.
       @return a boolean success value.
       @note: the keyword is assumed to contain only ASCII characters.
       A match requires a string match not followed by a valid ASCII
       identifier character.
     */
    int len;
    if (ustr_match_str(str, keyword, &len) && !qe_isalnum_(str[len])) {
        if (lenp)
            *lenp = len;
        return 1;
    }
    return 0;
}

/*---------------- Functions for handling keys ----------------*/

/* should move to a separate module */
static unsigned short const keycodes[] = {
    KEY_SPC, KEY_DEL, KEY_RET, KEY_LF, KEY_ESC, KEY_TAB,
    KEY_LEFT, KEY_RIGHT, KEY_UP, KEY_DOWN,
    KEY_HOME, KEY_END, KEY_PAGEUP, KEY_PAGEDOWN,
    KEY_PAGEUP, KEY_PAGEDOWN, KEY_INSERT, KEY_DELETE,
    KEY_DEFAULT, KEY_NONE, KEY_UNKNOWN, KEY_QUIT, KEY_CLOSE, KEY_EXIT,
    KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5,
    KEY_F6, KEY_F7, KEY_F8, KEY_F9, KEY_F10,
    KEY_F11, KEY_F12, KEY_F13, KEY_F14, KEY_F15,
    KEY_F16, KEY_F17, KEY_F18, KEY_F19, KEY_F20,
    '{', '}', '|',
};

static const char * const keystr[countof(keycodes)] = {
    "SPC", "DEL", "RET", "LF", "ESC", "TAB",
    "left", "right", "up", "down",
    "home", "end", "pageup", "pagedown",
    "prior", "next", "insert", "delete",
    "default", "none", "unknown", "QUIT", "CLOSE", "EXIT",
    "f1", "f2", "f3", "f4", "f5", "f6", "f7", "f8", "f9", "f10",
    "f11", "f12", "f13", "f14", "f15", "f16", "f17", "f18", "f19", "f20",
    "LB", "RB", "VB",
};

int find_key_suffix(const char *str, char c)
{
    size_t len = strlen(str);
    int i;

    if (len >= 2 && str[len - 1] == '-') {
        if (str[len - 2] == 'M')
            return KEY_META((u8)c);
        if (str[len - 2] == 'C')
            return KEY_CTRL((u8)c);
        if (qe_isalpha((u8)str[len - 2]))
            return 1;
    }
    for (i = 0; i < countof(keycodes); i++) {
        const char *key = keystr[i];
        size_t klen = strlen(key) - 1;
        if (*key && klen <= len && key[klen] == c && !memcmp(key, str + len - klen, klen))
            return keycodes[i];
    }
    return -1;
}

int compose_keys(unsigned int *keys, int *nb_keys)
{
    unsigned int *keyp;

    if (*nb_keys < 2)
        return 0;

    /* compose KEY_ESC as META prefix */
    keyp = keys + *nb_keys - 2;
    if (keyp[0] == KEY_ESC && keyp[1] != KEY_ESC) {
        if (keyp[1] <= 0xff || KEY_IS_ESC1(keyp[1])) {
            keyp[0] = KEY_META(keyp[1]);
            --*nb_keys;
            return 1;
        }
    }
    return 0;
}

/* CG: this code is still quite inelegant */
static int strtokey1(const char **pp)
{
    const char *p, *p1, *q;
    int i, key;

    /* should return KEY_NONE at end and KEY_UNKNOWN if unrecognized */
    p = *pp;

    /* scan for separator */
    for (p1 = p; *p1 && *p1 != ' ' && !(*p1 == ',' && p1[1] == ' '); p1++)
        continue;

    for (i = 0; i < countof(keycodes); i++) {
        if (strstart(p, keystr[i], &q) && q == p1) {
            key = keycodes[i];
            *pp = p1;
            return key;
        }
    }
#if 0
    if (p[0] == 'f' && p[1] >= '1' && p[1] <= '9') {
        i = p[1] - '0';
        p += 2;
        if (qe_isdigit(*p))
            i = i * 10 + *p++ - '0';
        key = KEY_F1 + i - 1;
        *pp = p1;
        return key;
    }
#endif
    /* Should also support backslash escapes: \000 \x00 \u0000 */
    /* Should also support ^x and syntax and Ctrl- prefix for control keys */
    key = utf8_decode(&p);
    // XXX: Should assume unknown function key if p != p1 */
    // FIXME: this breaks string macros: "Hello SPC world! RET" @@@
    if (p != p1)
        return -1;
    *pp = p;
    return key;
}

int get_modified_key(int key, int state) {
    if (state & KEY_STATE_CONTROL) {
        /* Control: generate KEY_CONTROL except for
         * standard keys.
         */
        //if (key == 'h' || key == 'i' || key == 'j' || key == 'm' || key == '[')
        //    key = KEY_CONTROL(key);
        //else
        if (key == ' '
        ||  (key >= '@' && key <= 0x5F)
        ||  (key >= 'a' && key <= 'z'))
            key = KEY_CTRL(key);
        else
        if (key == '?')
            key = 127;
        else
            key = KEY_CONTROL(key);
    }
    if (state & KEY_STATE_SHIFT) {
        if (key < 32 || key == 127 || KEY_IS_SPECIAL(key))
            key = KEY_SHIFT(key);
    }
    if (state & (KEY_STATE_META | KEY_STATE_COMMAND)) {
        /* Alt and Command/Hyper map to META */
        key = KEY_META(key);
    }
    return key;
}

int strtokey(const char **pp)
{
    const char *p;
    int key, state = 0;

    p = *pp;
    while ((key = strtokey1(&p)) < 0) {
        if (p[0] == 'M' && p[1] == '-') {
            state |= KEY_STATE_META;
            p += 2;
        } else
        if (p[0] == 'C' && p[1] == '-') {
            state |= KEY_STATE_CONTROL;
            p += 2;
        } else
        if (p[0] == 'S' && p[1] == '-') {
            state |= KEY_STATE_SHIFT;
            p += 2;
        } else
        if (state) {
            while (*p && *p != ' ' && !(*p == ',' && p[1] == ' '))
                p++;
            *pp = p;
            return KEY_UNKNOWN;
        } else {
            key = utf8_decode(&p);
            break;
        }
    }
    *pp = p;
    return get_modified_key(key, state);
}

int strtokeys(const char *str, unsigned int *keys,
              int max_keys, const char **endp) {
    int key, nb_keys;
    const char *p;

    p = str;
    nb_keys = 0;

    while (qe_skip_spaces(&p)) {
        key = strtokey(&p);
        keys[nb_keys++] = key;
        compose_keys(keys, &nb_keys);
        if (*p == ',' && p[1] == ' ') {
            p += 2;
            break;
        }
        if (nb_keys >= max_keys)
            break;
    }
    if (endp)
        *endp = p;
    return nb_keys;
}

int buf_put_key(buf_t *out, int key) {
    /*@API buf
       Encode a key as a qemacs string into a fixed length buffer
       @argument `bp` a valid pointer to fixed length buffer
       @argument `key` a key value
       @return the number of bytes produced in the destination array,
       not counting the null terminator.
       @note Recurse at most once for meta keys.
     */
    int i, start = out->len;

    for (i = 0; i < countof(keycodes); i++) {
        if (keycodes[i] == key) {
            return buf_puts(out, keystr[i]);
        }
    }
    if (key >= 0xE200 && key < 0xF000) {
        if ((key & KEY_META(0)) == KEY_META(0))
            buf_puts(out, "M-");
        if ((key & KEY_CONTROL(0)) == KEY_CONTROL(0))
            buf_puts(out, "C-");
        if ((key & KEY_SHIFT(0)) == KEY_SHIFT(0))
            buf_puts(out, "S-");
        // Should handle special cases: C-i... @@@
        if (key & 0x100)
            buf_put_key(out, key & ~0xE00);
        else
            buf_put_key(out, key & 0xff);
    } else
        // FIXME: handle @-_  @@@
    if (key >= KEY_CTRL('@') && key <= KEY_CTRL('_')) {
        buf_printf(out, "C-%c", (int)qe_tolower(key + 'A' - 1));
    } else {
        buf_putc_utf8(out, key);
    }
    return out->len - start;
}

int buf_put_keys(buf_t *out, unsigned int *keys, int nb_keys)
{
    /*@API buf
       Encode a sequence of keys as a qemacs strings into a fixed length buffer
       @argument `bp` a valid pointer to fixed length buffer
       @argument `keys` a valid pointer to an array of keys
       @argument `nb_keys` the number of keys to encode.
       @return the number of bytes produced in the destination array,
       not counting the null terminator.
     */
    int i, start = out->len;

    for (i = 0; i < nb_keys; i++) {
        if (i != 0)
            buf_put_byte(out, ' ');
        buf_put_key(out, keys[i]);
    }
    return out->len - start;
}

int is_shift_key(int key) {
    return qe_isupper(key) || KEY_IS_SHIFT(key);
}

/*---- StringArray functions ----*/

/* set one string. */
StringItem *set_string(StringArray *cs, int index, const char *str, int group)
{
    StringItem *v;
    int len;

    // XXX: negative index from the end?
    if (!cs || index < 0 || index >= cs->nb_items)
        return NULL;

    len = strlen(str);
    v = qe_malloc_hack(StringItem, len);
    if (!v)
        return NULL;
    v->selected = 0;
    v->group = group;
    memcpy(v->str, str, len + 1);
    qe_free(&cs->items[index]);
    cs->items[index] = v;
    return v;
}

/* make a generic array alloc */
StringItem *add_string(StringArray *cs, const char *str, int group) {
    if (!cs)
        return NULL;
    if (cs->nb_items >= cs->nb_allocated) {
        int n = cs->nb_allocated + 32;
        if (!qe_realloc_array(&cs->items, n))
            return NULL;
        cs->nb_allocated = n;
    }
    cs->items[cs->nb_items++] = NULL;
    return set_string(cs, cs->nb_items - 1, str, group);
}

int remove_string(StringArray *cs, const char *str) {
    int i, j, count = 0;
    if (cs) {
        for (i = j = 0; i < cs->nb_items; i++) {
            if (cs->items[i] && strcmp(cs->items[i]->str, str)) {
                cs->items[j++] = cs->items[i];
            } else {
                qe_free(&cs->items[i]);
                count++;
            }
        }
        cs->nb_items = j;
    }
    return count;
}

void sort_strings(StringArray *cs, int (*sort_func)(const void *p1, const void *p2))
{
    qsort(cs->items, cs->nb_items, sizeof(StringItem *), sort_func);
}

int remove_duplicate_strings(StringArray *cs) {
    int i, j, count = 0;
    if (cs && cs->nb_items > 1) {
        for (i = j = 1; i < cs->nb_items; i++) {
            if (cs->items[i] && strcmp(cs->items[i]->str, cs->items[j - 1]->str)) {
                cs->items[j++] = cs->items[i];
            } else {
                qe_free(&cs->items[i]);
                count++;
            }
        }
        cs->nb_items = j;
    }
    return count;
}

void free_strings(StringArray *cs) {
    int i;
    for (i = 0; i < cs->nb_items; i++)
        qe_free(&cs->items[i]);
    qe_free(&cs->items);
    memset(cs, 0, sizeof(StringArray));
}

/*---- Dynamic buffers with static allocation ----*/

int buf_write(buf_t *bp, const void *src, int size)
{
    /*@API buf
       Write an array of bytes to a fixed length buffer.
       @argument `bp` a valid pointer to fixed length buffer
       @argument `src` a valid pointer to an array of bytes
       @argument `size` the number of bytes to write.
       @return the number of bytes actually written.
       @note content is truncated if it does not fit in the available
       space in the destination buffer.
     */
    int n = 0;

    if (bp->pos < bp->size) {
        n = bp->size - bp->pos - 1;
        if (n > size)
            n = size;
        memcpy(bp->buf + bp->len, src, n);
        bp->len += n;
        bp->buf[bp->len] = '\0';
    }
    bp->pos += size;
    return n;
}

int buf_put_word(buf_t *bp, const char *str)
{
    /*@API buf
       Append a word to a fixed length buffer. Insert a space
       if buffer is not empty.
       @argument `bp` a valid pointer to fixed length buffer
       @argument `str` a valid pointer to a C string
       @return the number of bytes actually written.
     */
    int n = 0;
    if (bp->pos) n = buf_put_byte(bp, ' ');
    return n + buf_puts(bp, str);
}

int buf_printf(buf_t *bp, const char *fmt, ...)
{
    /*@API buf
       Format contents at the end of a fixed length buffer.
       @argument `bp` a valid pointer to fixed length buffer
       @argument `fmt` a valid pointer to a format string
       @return the number of bytes actually written.
     */
    va_list ap;
    char *dest = NULL;
    int size = 0;
    int written = 0;
    int len;

    if (bp->pos < bp->size) {
        dest = bp->buf + bp->pos;
        size = bp->size - bp->pos;
    }
    va_start(ap, fmt);
    len = vsnprintf(dest, size, fmt, ap);
    va_end(ap);

    if (bp->pos < bp->size) {
        written = (len < size) ? len : size - 1;
        bp->len += written;
    }
    bp->pos += len;
    return written;
}

int buf_putc_utf8(buf_t *bp, char32_t c)
{
    /*@API buf
       Encode a codepoint in UTF-8 at the end of a fixed length buffer.
       @argument `bp` a valid pointer to fixed length buffer
       @argument `c` a valid codepoint to encode
       @return the number of bytes actually written.
       @note: if the conversion does not fit in the destination, the
       `len` field is not updated to avoid partial UTF-8 sequences.
     */
    if (c < 0x80) {
        bp->pos++;
        if (bp->pos < bp->size) {
            bp->buf[bp->len++] = c;
            bp->buf[bp->len] = '\0';
            return 1;
        } else {
            return 0;
        }
    } else {
        char buf[6];
        int len;

        len = utf8_encode(buf, c);
        /* avoid appending a partial UTF-8 sequence */
        if (bp->pos + len < bp->size) {
            memcpy(bp->buf + bp->len, buf, len);
            bp->pos += len;
            bp->len += len;
            bp->buf[bp->len] = '\0';
            return len;
        }
        bp->pos += len;
        return 0;
    }
}

int strsubst(char *buf, int buf_size, const char *from,
             const char *s1, const char *s2)
{
    const char *p, *q;
    buf_t outbuf, *out;

    out = buf_init(&outbuf, buf, buf_size);

    p = from;
    while ((q = strstr(p, s1)) != NULL) {
        buf_write(out, p, q - p);
        buf_puts(out, s2);
        p = q + strlen(s1);
    }
    buf_puts(out, p);

    return out->pos;
}

int strquote_byte(char *dest, int size, unsigned char ch, int flags) {
    /*@API utils.string
       Encode a byte as a source code escape sequence
       @argument `dest` a valid pointer to an array of bytes
       @argument `size` the length of the destination array
       @argument `ch` a byte value to encode as source
       @argument `flags` a boolean indicating if control codes should appear
       as hex escapes or control escapes (eg: `\x10` or `\^P` for `ch = 16`).
       `flags` is a combination of
       `SQB_USE_DEFAULT` for default formatting
       `SQB_USE_CONTROL` to use `\^X` form for control codes
       `SQB_USE_EXTENDED` to use `\e` for 27 and `\b` for 8
       @return the number of bytes produced in the destination array,
       not counting the null terminator
     */
    int c;
    if (((void)(c = 'n'), ch == '\n')
    ||  ((void)(c = 'r'), ch == '\r')
    ||  ((void)(c = 't'), ch == '\t')
    ||  ((void)(c = 'f'), ch == '\f')
    ||  ((void)(c = 'b'), ch == '\010' && (flags & SQB_USE_EXTENDED))
    ||  ((void)(c = 'e'), ch == '\033' && (flags & SQB_USE_EXTENDED))
    ||  ((void)(c = '\''), ch == '\'')      // XXX: need flag to make this optional
    ||  ((void)(c = '\"'), ch == '\"')      // XXX: need flag to make this optional
    ||  ((void)(c = '\\'), ch == '\\')) {
        return snprintf(dest, size, "\\%c", c);
    } else
    if (ch < 32 && (flags & SQB_USE_CONTROL)) {
        return snprintf(dest, size, "\\^%c", (ch + '@') & 127);
    } else
    if (ch >= 32 && ch < 127) {
        if (size > 1) {
            dest[0] = ch;
            dest[1] = '\0';
        } else
        if (size > 0) {
            dest[0] = '\0';
        }
        return 1;
    } else {
        // XXX: need flag to control this
        return snprintf(dest, size, "\\x%02X", ch);
    }
}

int strquote(char *dest, int size, const char *str, int len, int flags) {
    /*@API utils.string
       Encode a string using source code escape sequences
       @argument `dest` a valid pointer to an array of bytes
       @argument `size` the length of the destination array
       @argument `src` a pointer to a string to encode
       @argument `len` the number of bytes to encode
       @argument `flags` a boolean indicating if control codes should appear
       as hex escapes or control escapes (eg: `\x10` or `\^P` for `ch = 16`).
       `flags` is a combination of
       `SQB_USE_DEFAULT` for default formatting
       `SQB_USE_CONTROL` to use `\^X` form for control codes
       `SQB_USE_EXTENDED` to use `\e` for 27 and `\b` for 8
       @return the length of the converted string, not counting the null
       terminator, possibly longer than the destination array length.
       @note if `src` is a null pointer, the string `null` is output
       otherwise a double quoted string is produced.
     */
    buf_t out[1];
    buf_init(out, dest, size);
    if (str) {
        int i;
        if (len < 0)
            len = strlen(str);
        buf_put_byte(out, '"');
        for (i = 0; i < len; i++)
            buf_quote_byte(out, str[i], flags);
        buf_put_byte(out, '"');
    } else {
        buf_puts(out, "null");
    }
    return out->pos;
}

#if 0
/* TODO */
int strunquote(char *dest, int size, const char *str, int len)
{
}
#endif

int buf_quote_byte(buf_t *bp, unsigned char ch, int flags) {
    /*@API buf
       Encode a byte as a source code escape sequence into a fixed length buffer
       @argument `bp` a valid pointer to fixed length buffer
       @argument `ch` a byte value to encode as source
       @argument `flags` a boolean indicating if control codes should appear
       as hex escapes or control escapes (eg: `\x10` or `\^P` for `ch = 16`).
       `flags` is a combination of
       `SQB_USE_DEFAULT` for default formatting
       `SQB_USE_CONTROL` to use `\^X` form for control codes
       `SQB_USE_EXTENDED` to use `\e` for 27 and `\b` for 8
       @return the number of bytes produced in the destination array,
       not counting the null terminator
     */
    char *dest = NULL;
    int size = 0;
    int written = 0;
    int len;

    if (bp->pos < bp->size) {
        dest = bp->buf + bp->pos;
        size = bp->size - bp->pos;
    }
    len = strquote_byte(dest, size, ch, flags);
    if (bp->pos < bp->size) {
        written = (len < size) ? len : size - 1;
        bp->len += written;
    }
    bp->pos += len;
    return written;
}

/*---------------- base 64 encoding ----------------*/

char *qe_encode64(const void *src, size_t len, size_t *sizep)
{
    const u8 *p = src;
    size_t size = (len + 2) / 3 * 4 + 1;
    size_t j = 0;
    char *buf = qe_malloc_bytes(size);
    if (buf != NULL) {
        static const char dict[64] =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        size_t i;
        uint32_t val;
        for (i = 0; i + 2 < len; i += 3) {
            val = (p[i] << 16) | (p[i + 1] << 8) | p[i + 2];
            buf[j++] = dict[val >> 18];
            buf[j++] = dict[(val >> 12) & 0x3f];
            buf[j++] = dict[(val >> 6) & 0x3f];
            buf[j++] = dict[val & 0x3f];
        }
        switch (len - i) {
        case 2:
            val = (p[i] << 16) | (p[i + 1] << 8);
            buf[j++] = dict[val >> 18];
            buf[j++] = dict[(val >> 12) & 0x3f];
            buf[j++] = dict[(val >> 6) & 0x3f];
            buf[j++] = '=';
            break;
        case 1:
            val = p[i] << 16;
            buf[j++] = dict[val >> 18];
            buf[j++] = dict[(val >> 12) & 0x3f];
            buf[j++] = '=';
            buf[j++] = '=';
            break;
        default:
        case 0:
            break;
        }
        buf[j] = '\0';
    }
    *sizep = j;
    return buf;
}

void *qe_decode64(const char *src, size_t len, size_t *sizep)
{
    size_t size = (len + 3) / 4 * 3 + 1;
    size_t j = 0;
    u8 *buf = qe_malloc_bytes(size);
    if (buf != NULL) {
        int shift = 0;
        size_t i;
        for (i = 0; i < len; i++) {
            //static const char Base64[] =
            //	"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            char ch = src[i];
            int val = ch & 0xff;
            if (ch == '=')
                break;
            if (ch >= 'A' && ch <= 'Z')
                val -= 'A';
            else
            if (ch >= 'a' && ch <= 'z')
                val -= 'a' - 26;
            else
            if (ch >= '0' && ch <= '9')
                val -= '0' - 52;
            else
            if (ch == '+')
                val = 62;
            else
            if (ch == '/')
                val = 63;
            else
                continue;
            switch (shift++ & 3) {
            case 0:
                buf[j] = val << 2;
                break;
            case 1:
                buf[j++] |= val >> 4;
                buf[j] = (val << 4) & 0xff;
                break;
            case 2:
                buf[j++] |= val >> 2;
                buf[j] = (val << 6) & 0xff;
                break;
            case 3:
                buf[j++] |= val;
                break;
            }
        }
        buf[j] = '\0';
    }
    *sizep = j;
    return buf;
}

/*---------------- allocation routines ----------------*/

void *qe_malloc_bytes(size_t size) {
    /*@API memory
       Allocate an uninitialized block of memory of a given size in
       bytes.
       @argument `size` the number of bytes to allocate.
       @return a pointer to allocated memory, aligned on the maximum
       alignment size.
     */
    return (malloc)(size);
}

void *qe_mallocz_bytes(size_t size) {
    /*@API memory
       Allocate a block of memory of a given size in bytes initialized
       to all bits zero.
       @argument `size` the number of bytes to allocate.
       @return a pointer to allocated memory, aligned on the maximum
       alignment size.
     */
    void *p = (malloc)(size);
    if (p)
        memset(p, 0, size);
    return p;
}

void *qe_malloc_dup_bytes(const void *src, size_t size) {
    /*@API memory
       Allocate a block of memory of a given size in bytes initialized
       as a copy of an existing object.
       @argument `src` a valid pointer to the object to duplicate.
       @argument `size` the number of bytes to allocate.
       @return a pointer to allocated memory, aligned on the maximum
       alignment size.
     */
    void *p = (malloc)(size);
    if (p)
        memcpy(p, src, size);
    return p;
}

char *qe_strdup(const char *str) {
    /*@API memory
       Allocate a copy of a string.
       @argument `src` a valid pointer to a string to duplicate.
       @return a pointer to allocated memory, aligned on the maximum
       alignment size.
     */
    size_t size = strlen(str) + 1;
    char *p = (malloc)(size);
    if (p)
        memcpy(p, str, size);
    return p;
}

char *qe_strndup(const char *str, size_t n) {
    /*@API memory
       Allocate a copy of a portion of a string.
       @argument `src` a valid pointer to a string to duplicate.
       @argument `n` the number of characters to duplicate.
       @return a pointer to allocated memory, aligned on the maximum
       alignment size.
     */
    size_t len = strnlen(str, n);
    char *p = (malloc)(len + 1);
    if (p) {
        memcpy(p, str, len);
        p[len] = '\0';
    }
    return p;
}

void *qe_realloc_bytes(void *pp, size_t size) {
    /*@API memory
       reallocate a block of memory to a different size.
       @argument `pp` the address of a possibly null pointer to a
       block to reallocate. `pp` is updated with the new pointer
       if reallocation is successful.
       @argument `size` the new size for the object.
       @return a pointer to allocated memory, aligned on the maximum
       alignment size.
       @note this API makes it easier to check for success separately
       from modifying the existing pointer, which is unchanged if
       reallocation fails. This approach is not strictly conforming,
       it assumes all pointers have the same size and representation,
       which is mandated by POSIX.
       We use memcpy to avoid compiler optimisation issues with the
       syntax `*(void **)pp = p;` that violates the strict aliasing rule.
     */
    void *p;
    memcpy(&p, pp, sizeof(p));
    p = (realloc)(p, size);
    if (p || !size)
        memcpy(pp, &p, sizeof(p));
    return p;
}

/*---------------- bounded strings ----------------*/

/* get the n-th string from a `|` separated list */
bstr_t bstr_get_nth(const char *s, int n) {
    bstr_t bs;

    for (bs.s = s;; s++) {
        if (*s == '\0' || *s == '|') {
            if (n-- == 0) {
                bs.len = s - bs.s;
                break;
            }
            if (*s) {
                bs.s = s + 1;
            } else {
                bs.len = 0;
                bs.s = NULL;
                break;
            }
        }
    }
    return bs;
}

/* get the first string from a list and push pointer */
bstr_t bstr_token(const char *s, int sep, const char **pp) {
    bstr_t bs = { s, 0 };

    if (s) {
        /* XXX: should special case spaces? */
        for (; *s != '\0' && *s != sep; s++)
            continue;

        bs.len = s - bs.s;
    }
    if (pp) {
        *pp = (s && *s) ? s + 1 : NULL;
    }
    return bs;
}

/*---------------- qe_qsort_r ----------------*/

/* Our own implementation of qsort_r() since it is not available
 * on some targets, such as OpenBSD.
 */

typedef void (*exchange_f)(void *a, void *b, size_t size);

static void exchange_bytes(void *a, void *b, size_t size) {
    unsigned char t;
    unsigned char *ac = (unsigned char *)a;
    unsigned char *bc = (unsigned char *)b;

    while (size-- > 0) {
        t = *ac;
        *ac++ = *bc;
        *bc++ = t;
    }
}

static void exchange_ints(void *a, void *b, size_t size) {
    int *ai = (int *)a;
    int *bi = (int *)b;

    for (size /= sizeof(int); size-- != 0;) {
        int t = *ai;
        *ai++ = *bi;
        *bi++ = t;
    }
}

static void exchange_one_int(void *a, void *b, size_t size) {
    int *ai = (int *)a;
    int *bi = (int *)b;
    int t = *ai;
    *ai = *bi;
    *bi = t;
}

#if LONG_MAX != INT_MAX
static void exchange_longs(void *a, void *b, size_t size) {
    long *ai = (long *)a;
    long *bi = (long *)b;

    for (size /= sizeof(long); size-- != 0;) {
        long t = *ai;
        *ai++ = *bi;
        *bi++ = t;
    }
}

static void exchange_one_long(void *a, void *b, size_t size) {
    long *ai = (long *)a;
    long *bi = (long *)b;
    long t = *ai;
    *ai = *bi;
    *bi = t;
}
#endif

static inline exchange_f exchange_func(void *base, size_t size) {
    exchange_f exchange = exchange_bytes;
#if LONG_MAX != INT_MAX
    if ((((uintptr_t)base | (uintptr_t)size) & (sizeof(long) - 1)) == 0) {
        exchange = exchange_longs;
        if (size == sizeof(long))
            exchange = exchange_one_long;
    } else
#endif
    if ((((uintptr_t)base | (uintptr_t)size) & (sizeof(int) - 1)) == 0) {
        exchange = exchange_ints;
        if (size == sizeof(int))
            exchange = exchange_one_int;
    }
    return exchange;
}

static inline void *med3_r(void *a, void *b, void *c, void *thunk,
                           int (*compare)(void *, const void *, const void *))
{
    return compare(thunk, a, b) < 0 ?
        (compare(thunk, b, c) < 0 ? b : (compare(thunk, a, c) < 0 ? c : a )) :
        (compare(thunk, b, c) > 0 ? b : (compare(thunk, a, c) < 0 ? a : c ));
}

#define MAXSTACK 64

void qe_qsort_r(void *base, size_t nmemb, size_t size, void *thunk,
                int (*compare)(void *, const void *, const void *))
{
    /*@API utils
       Sort an array using a comparison function with an extra opaque
       argument.
       @argument `base` a valid pointer to an array of objects,
       @argument `nmemb` the number of elements in the array,
       @argument `size` the object size in bytes,
       @argument `thunk` the generic argument to pass to the comparison
       function,
       @argument `compare` a function pointer for a comparison function
       taking 3 arguments: the `thunk` argument and pointers to 2
       objects from the array, returning an integer whose sign indicates
       their relative position according to the sort order.
       @note this function behaves like OpenBSD's `qsort_r()`, the
       implementation is non recursive using a combination of quicksort
       and insertion sort for small chunks. The GNU lib C on linux also
       has a function `qsort_r()` with similar semantics but a different
       calling convention.
     */
    struct {
        unsigned char *base;
        size_t count;
    } stack[MAXSTACK], *sp;
    size_t m0, n;
    unsigned char *lb, *m, *i, *j;
    exchange_f exchange = exchange_func(base, size);

    if (nmemb < 2 || size <= 0)
        return;

    sp = stack;
    sp->base = base;
    sp->count = nmemb;
    sp++;
    while (sp-- > stack) {
        lb = sp->base;
        n = sp->count;

        while (n >= 7) {
            /* partition into two segments */
            i = lb + size;
            j = lb + (n - 1) * size;
            /* select pivot and exchange with 1st element */
            m0 = (n >> 2) * size;
            /* should use median of 3 or 9 */
            m = med3_r(lb + m0, lb + 2 * m0, lb + 3 * m0, thunk, compare);

            exchange(lb, m, size);

            m0 = n - 1;  /* m is the offset of j */
            for (;;) {
                while (i < j && compare(thunk, lb, i) > 0) {
                    i += size;
                }
                while (j >= i && compare(thunk, j, lb) > 0) {
                    j -= size;
                    m0--;
                }
                if (i >= j)
                    break;
                exchange(i, j, size);
                i += size;
                j -= size;
                m0--;
            }

            /* pivot belongs in A[j] */
            exchange(lb, j, size);

            /* keep processing smallest segment,
            * and stack largest */
            n = n - m0 - 1;
            if (m0 < n) {
                if (n > 1) {
                    sp->base = j + size;
                    sp->count = n;
                    sp++;
                }
                n = m0;
            } else {
                if (m0 > 1) {
                    sp->base = lb;
                    sp->count = m0;
                    sp++;
                }
                lb = j + size;
            }
        }
        /* Use insertion sort for small fragments */
        for (i = lb + size, j = lb + n * size; i < j; i += size) {
			for (m = i; m > lb && compare(thunk, m - size, m) > 0; m -= size)
                exchange(m, m - size, size);
        }
    }
}

/*---- Unicode and UTF-8 support ----*/

/* Compute tty width of unicode characters.  This is a modified
 * implementation of wcwidth() from Markus Kuhn. We handle most
 * non spacing and enclosing combining characters.
 * file generated by unicode_gen.c, defines:
 * int qe_wcwidth(char32_t ucs);
 * int qe_wcwidth_variant(char32_t ucs);
 */
#include "wcwidth.c"

#ifdef CONFIG_TINY
char32_t qe_wcunaccent(char32_t c) { return c; }
char32_t qe_wctolower(char32_t c) { return qe_tolower(c); }
char32_t qe_wctoupper(char32_t c) { return qe_toupper(c); }
#endif

/* UTF-8 specific tables */

#define REP2(x)    x, x
#define REP4(x)    x, x, x, x
#define REP8(x)    REP4(x), REP4(x)
#define REP16(x)   REP4(x), REP4(x), REP4(x), REP4(x)
#define REP32(x)   REP16(x), REP16(x)
#define REP64(x)   REP16(x), REP16(x), REP16(x), REP16(x)
#define REP128(x)  REP64(x), REP64(x)
#define REP256(x)  REP64(x), REP64(x), REP64(x), REP64(x)

unsigned char const utf8_length[256] = {
    REP128(1),  /* [0x00...0x7F] are self-encoding ASCII bytes */
    REP64(1),   /* [0x80...0xBF] are invalid prefix bytes, could use 0 */
    /* 0xC0 and 0xC1 are invalid leading bytes for strict parsing */
    REP32(2),   /* [0xC0...0xDF] leading bytes of 2 byte sequences */
    REP16(3),   /* [0xE0...0xEF] leading bytes of 3 byte sequences */
    REP8(4),    /* [0xF0...0xF7] leading bytes of 4 byte sequences */
    REP4(5),    /* [0xF8...0xFB] leading bytes of 5 byte sequences */
    REP2(6),    /* [0xFC...0xFD] leading bytes of 6 byte sequences */
    1,          /* 0xFE is invalid in UTF-8 encoding */
    1,          /* 0xFF is invalid in UTF-8 encoding */
};

static char32_t const utf8_min_code[7] = {
    0, 0, 0x80, 0x800, 0x10000, 0x00200000, 0x04000000,
};

char32_t utf8_decode_strict(const char **pp) {
    /*@API utils
       Return the UTF-8 encoded code point at `*pp` and increment `*pp`
       to point to the next code point.
       Strict decoding is performed, any encoding error returns INVALID_CHAR:
       - invalid lead bytes 0x80..0xC1, 0xF8..0xFF
       - overlong encodings
       - low and high surrogate codes
       - special codes 0xfffe and 0xffff
       - code points beyond CHARCODE_MAX
     */
    char32_t c, c1;
    const u8 *p;

    p = (const u8 *)*pp;
    c = *p++;
    if (c < 128) {
        /* fast case for ASCII */
    } else {
        int i, len = utf8_length[c];
        if (len < 2)
            goto fail; /* can only be multi byte code here */
        c &= (0x1f << 2) >> len;
        for (i = 1;;) {
            c1 = *p ^ 0x80;
            if (c1 > 0x3f)
                goto fail;
            p++;
            c = (c << 6) + c1;
            if (++i == len)
                break;
        }
        /* exclude non canonical sequences */
        // min bit length: 8, 6+6, 5+6+6, 4+6+6+6, 3+6+6+6+6, 2+6+6+6+6+6
        //                 7+5*(n-2)
        // if (c < 0x80U << (5 * (len - 2)))
        if (c < utf8_min_code[len])
            goto fail;
        /* exclude surrogate pairs */
        if (c >= 0xd800 && c <= 0xdfff)
            goto fail;
        /* exclude special codes and invalid code points */
        if (c == 0xfffe || c == 0xffff || c > 0x10ffff)
            goto fail;
    }
    *pp = (const char *)p;
    return c;
 fail:
    *pp = (const char *)p;
#define INVALID_CHAR 0xfffd
    return INVALID_CHAR;
}

static unsigned char const utf8x_length[0x100 - 0xC0] = {
    REP32(2),   /* [0xC0...0xDF] leading bytes of 2 byte sequences */
    REP16(3),   /* [0xE0...0xEF] leading bytes of 3 byte sequences */
    REP8(4),    /* [0xF0...0xF7] leading bytes of 4 byte sequences */
    REP4(5),    /* [0xF8...0xFB] leading bytes of 5 byte sequences */
    REP2(6),    /* [0xFC...0xFD] leading bytes of 6 byte sequences */
    REP2(6),    /* [0xFE...0xFF] leading bytes of 6 byte sequences */
};

#define RUN2(x)    (x)+0, (x)+1
#define RUN4(x)    (x)+0, (x)+1, (x)+2, (x)+3
#define RUN8(x)    RUN4(x), RUN4((x)+4)
#define RUN16(x)   RUN4(x), RUN4((x)+4), RUN4((x)+8), RUN4((x)+12)
#define RUN32(x)   RUN16(x), RUN16((x)+16)

static unsigned char const utf8x_bits[0x100 - 0xC0] = {
    RUN32(0),   /* [0xC0...0xDF] leading bytes of 2 byte sequences */
    RUN16(0),   /* [0xE0...0xEF] leading bytes of 3 byte sequences */
    RUN8(0),    /* [0xF0...0xF7] leading bytes of 4 byte sequences */
    RUN4(0),    /* [0xF8...0xFB] leading bytes of 5 byte sequences */
    RUN2(0),    /* [0xFC...0xFD] leading bytes of 6 byte sequences */
    RUN2(2),    /* [0xFE...0xFF] leading bytes of 6 byte sequences */
};

char32_t utf8_decode(const char **pp) {
    /*@API utils
       Return the UTF-8 encoded code point at `*pp` and increment `*pp`
       to point to the next code point.
       Lax decoding is performed:
       - stray trailing bytes 0x80..0xBF return a single byte
       - overlong encodings, surrogates and special codes are accepted
       - 32-bit codes are produced by 0xFE and 0xFF lead bytes if followed
       by 5 trailing bytes
     */
    const u8 *p = (const u8 *)*pp;
    char32_t c = *p++;
    if (c < 0xC0) {
        /* fast case for ASCII and trailing bytes */
    } else {
        int i = 1;
        int len = utf8x_length[c - 0xC0];
        c = utf8x_bits[c - 0xC0];
        for (;;) {
            char32_t c1 = *p++ ^ 0x80;
            if (c1 > 0x3f) {
                p -= i;
                c = p[-1];
                break;
            }
            c = (c << 6) + c1;
            if (++i == len)
                break;
        }
    }
    *pp = (const char *)p;
    return c;
}

char32_t utf8_decode_prev(const char **pp, const char *start) {
    const char *p = *pp;
    while (p > start && (*--p & 0xC0) == 0x80)
        continue;
    *pp = p;
    return utf8_decode(&p);
}

int utf8_encode(char *q0, char32_t c) {
    /* note: the buffer must be at least 6 bytes long. Return number of
     * bytes copied. */
    char *q = q0;

    if (c < 0x80) {
        *q++ = c;
    } else {
        if (c < 0x800) {
            *q++ = (c >> 6) | 0xc0;
        } else {
            if (c < 0x10000) {
                *q++ = (c >> 12) | 0xe0;
            } else {
                if (c < 0x00200000) {
                    *q++ = (c >> 18) | 0xf0;
                } else {
                    if (c < 0x04000000) {
                        *q++ = (c >> 24) | 0xf8;
                    } else {
                        *q++ = (c >> 30) | 0xfc;
                        *q++ = ((c >> 24) & 0x3f) | 0x80;
                    }
                    *q++ = ((c >> 18) & 0x3f) | 0x80;
                }
                *q++ = ((c >> 12) & 0x3f) | 0x80;
            }
            *q++ = ((c >> 6) & 0x3f) | 0x80;
        }
        *q++ = (c & 0x3f) | 0x80;
    }
    return q - q0;
}

int utf8_to_char32(char32_t *dest, int dest_length, const char *str)
{
    const char *p;
    int pos;

    if (dest_length <= 0)
        return 0;

    p = str;
    for (pos = 0; pos + 1 < dest_length; pos++) {
        char32_t c = utf8_decode(&p);
        if (c == '\0')
            break;
        dest[pos] = c;
    }
    dest[pos] = 0;
    return pos;
}

int char32_to_utf8(char *dest, int dest_length, const char32_t *src, int src_length)
{
    buf_t outbuf, *out;
    int i;

    out = buf_init(&outbuf, dest, dest_length);

    for (i = 0; i < src_length; i++)
        buf_putc_utf8(out, src[i]);

    return out->pos;
}
