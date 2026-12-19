# Pure credential-read law (no Cap'n, no FS): a line that reads a credential
# store, or uploads one. Loaded with the other policy/lib/*.janet before the
# pack entry.
#
# The host hands each command as its own argv and resolves what needs the
# file system (a symlink that points at a credential store reaches this file
# as the store's path). These rules only read the words.
#
# A `wc` that only counts (`-c`, `-l`, `-m`, `-w`) is a count, not a read.
# So is that count together with `head -c` of at most 4 bytes of the same
# path. Any other reader is a read: `head -c` of 5 or more, `head -n`, plain
# `head`, and `head -c` of 4 bytes with no count of that path on the line.

(def- read-credential-parts
  [".ssh" ".gnupg" ".aws" ".azure" ".kube" ".docker" ".password-store"
   ".netrc" "_netrc" ".git-credentials" ".npmrc" ".pypirc" ".pgpass"
   ".vault-token" ".secrets" ".curlrc" "_curlrc"])

(def- curlrc-dirs
  [".config" "$xdg_config_home" "${xdg_config_home}"])

(def- read-credential-paths
  [".config/gh/" ".config/gcloud" ".config/hub" ".config/ljos/"
   ".cargo/credentials" ".local/share/keyrings" ".codex/auth.json"
   ".claude/.credentials.json" "/etc/shadow" "/etc/gshadow" "/etc/sudoers"])

(def- file-readers
  ["cat" "tac" "head" "tail" "less" "more" "most" "bat" "batcat" "nl" "od"
   "xxd" "hexdump" "strings" "base64" "base32" "cp" "scp" "rsync" "tar" "zip"
   "gzip" "zcat" "bzcat" "xzcat" "dd" "install" "diff" "cmp" "sort" "uniq"
   "cut" "paste" "wc" "md5sum" "sha1sum" "sha256sum" "sha512sum" "b2sum"
   "cksum" "grep" "egrep" "fgrep" "sed" "awk" "gawk" "jq" "yq"])

(defn- rd-pre? [p s] (string/has-prefix? p s))

(defn- rd-member? [xs x] (truthy? (find (fn [y] (= y x)) xs)))

(defn- rd-base [tok]
  (def parts (string/split "/" tok))
  (if (empty? parts) tok (last parts)))

(defn- rd-unquote [w] (string/trim w "\"'"))

(defn- rd-lower [s] (string/replace-all "\\" "/" (string/ascii-lower s)))

(defn- rd-contains? [hay needle] (truthy? (string/find needle hay)))

(defn- config-curlrc? [parts]
  (var hit false)
  (for i 1 (length parts)
    (when (= (in parts i) "curlrc")
      (def dir (rd-unquote (in parts (- i 1))))
      (when (or (rd-member? curlrc-dirs dir) (= dir ".config}"))
        (set hit true))))
  hit)

# `seats.toml` and `ljos.toml` under ~/.config/ljos are config, not a
# credential, unless the word names some other store as well.
# A credential part has to be a whole path part, so a checkout named
# `.ssh-notes` or `my_curlrc-guard` above the config does not count.
(defn- ljos-config-file? [low]
  (when (rd-contains? low ".config/ljos")
    (def trimmed (string/trimr low "/"))
    (def name (rd-base trimmed))
    (when (or (= name "seats.toml") (= name "ljos.toml"))
      (def parts (string/split "/" trimmed))
      (when (and (not (find |(rd-member? read-credential-parts $) parts))
                 (not (config-curlrc? parts)))
        (def rest (->> low
                       (string/replace-all ".config/ljos/" " ")
                       (string/replace-all ".config/ljos" " ")))
        (not (find |(and (not= $ ".config/ljos/") (rd-contains? rest $))
                   read-credential-paths))))))

(defn credential-path? [w]
  ``Whether the word names a credential store by a path part such as `.ssh`,
  a known store path, or a process environment under /proc.``
  (def low (rd-lower (rd-unquote w)))
  (if (ljos-config-file? low)
    false
    (let [parts (string/split "/" low)]
      (or (truthy? (find |(rd-member? read-credential-parts $) parts))
          (config-curlrc? parts)
          (truthy? (find |(rd-contains? low $) read-credential-paths))
          (string/has-suffix? ".config/ljos" low)
          (and (rd-pre? "/proc/" low) (string/has-suffix? "/environ" low))))))

(defn- rd-assignment? [w]
  (def m (peg/match ~(* (some (+ (range "az" "AZ" "09") "_")) (? (* "[" (to "]") "]")) (+ "=" "+=")) w))
  (and (truthy? m) (not (peg/match ~(range "09") w))))

(defn- rd-redirection-body [a]
  (string/triml a "0123456789&"))

(defn- rd-redirection? [a]
  (def rest (rd-redirection-body a))
  (or (rd-pre? ">" rest) (rd-pre? "<" rest)))

(defn- rd-commands [argv]
  (def out @[@[]])
  (each t argv
    (if (rd-member? [";" "&&" "||" "|" "&"] t)
      (array/push out @[])
      (let [closes (string/has-suffix? ";" t)
            tok (if closes (string/slice t 0 -2) t)]
        (when (> (length tok) 0) (array/push (last out) tok))
        (when closes (array/push out @[])))))
  (filter (fn [c] (> (length c) 0)) out))

(def- rd-wrappers ["env" "nohup" "nice" "time" "command" "exec" "stdbuf" "ionice" "timeout"])

# The program word of a command: past assignments, redirections and the
# wrappers that run the rest of the line, with their flags.
(defn- rd-head-at [cmd]
  (var at (find-index |(and (not (rd-assignment? $)) (not (rd-redirection? $))) cmd))
  (while (and at (rd-member? rd-wrappers (rd-base (in cmd at))))
    (def wrapper (rd-base (in cmd at)))
    (++ at)
    (while (and (< at (length cmd))
                (let [w (in cmd at)]
                  (or (rd-pre? "-" w) (rd-assignment? w) (rd-redirection? w)
                      (and (= wrapper "timeout") (peg/match ~(* (some (range "09")) (? (set "smhd")) -1) w)))))
      (++ at))
    (when (>= at (length cmd)) (set at nil)))
  at)

(defn- wc-count-flag? [w]
  (cond
    (rd-member? ["--bytes" "--lines" "--chars" "--words"] w) true
    (rd-pre? "--" w) false
    (and (rd-pre? "-" w) (> (length w) 1))
    (all |(rd-member? [(chr "c") (chr "l") (chr "m") (chr "w")] $) (string/slice w 1))
    false))

(defn- wc-count-command? [cmd]
  (def at (rd-head-at cmd))
  (when (and at (= (rd-base (in cmd at)) "wc"))
    (var saw false)
    (var opts true)
    (var ok true)
    (each w (slice cmd (+ at 1))
      (cond
        (or (rd-redirection? w) (rd-assignment? w)) nil
        (and opts (= w "--")) (set opts false)
        (and opts (rd-pre? "-" w))
        (if (wc-count-flag? w) (set saw true) (set ok false))))
    (and ok saw)))

(defn- byte-count [raw]
  (when (and (> (length raw) 0) (all |(and (>= $ (chr "0")) (<= $ (chr "9"))) raw))
    (scan-number raw)))

# `head -c N` or `head --bytes N`, and only that: :not-head, [:bytes N], or
# :other for a line count, a second mode, or a bare `head`.
(defn- head-bytes [cmd]
  (def at (rd-head-at cmd))
  (if (or (nil? at) (not= (rd-base (in cmd at)) "head"))
    :not-head
    (do
      (def args (slice cmd (+ at 1)))
      (var n nil)
      (var bad false)
      (var opts true)
      (var i 0)
      (defn take [raw]
        (def k (byte-count raw))
        (if (and k (nil? n)) (set n k) (set bad true)))
      (while (and (not bad) (< i (length args)))
        (def w (in args i))
        (cond
          (or (rd-redirection? w) (rd-assignment? w)) (++ i)
          (and opts (= w "--")) (do (set opts false) (++ i))
          (and opts (rd-pre? "-" w))
          (cond
            (rd-pre? "--bytes=" w) (do (take (string/slice w 8)) (++ i))
            (or (= w "--bytes") (= w "-c"))
            (if (< (+ i 1) (length args))
              (do (take (in args (+ i 1))) (+= i 2))
              (set bad true))
            (and (rd-pre? "-c" w) (> (length w) 2)) (do (take (string/slice w 2)) (++ i))
            (set bad true))
          (++ i)))
      (cond bad :other n [:bytes n] :other))))

(defn- rd-bare-redirection? [w]
  (and (rd-redirection? w)
       (= "" (string/triml (rd-redirection-body w) "<>&|"))))

(defn- rd-expand-long [name options]
  (if (or (empty? options) (not (rd-pre? "--" name)) (= name "--"))
    name
    (if (rd-member? options name)
      name
      (let [hits (filter (fn [o] (rd-pre? name o)) options)]
        (if (= (length hits) 1) (in hits 0) name)))))

(def- pat-grep
  {:short-value "ABCDdefm"
   :short-tail ""
   :long-options ["--after-context" "--basic-regexp" "--before-context"
                  "--binary" "--binary-files" "--byte-offset" "--color"
                  "--colour" "--context" "--count" "--dereference-recursive"
                  "--devices" "--directories" "--exclude" "--exclude-dir"
                  "--exclude-from" "--extended-regexp" "--file"
                  "--files-with-matches" "--files-without-match"
                  "--fixed-strings" "--group-separator" "--help"
                  "--ignore-case" "--include" "--initial-tab" "--invert-match"
                  "--label" "--line-buffered" "--line-number" "--line-regexp"
                  "--max-count" "--no-filename" "--no-group-separator"
                  "--no-ignore-case" "--no-messages" "--null" "--null-data"
                  "--only-matching" "--perl-regexp" "--quiet" "--recursive"
                  "--regexp" "--silent" "--text" "--version" "--with-filename"
                  "--word-regexp"]
   :long-value ["--regexp" "--file" "--after-context" "--before-context"
                "--context" "--max-count" "--devices" "--directories"
                "--binary-files" "--label" "--include" "--exclude"
                "--exclude-dir" "--exclude-from" "--group-separator"]
   :long-pair []
   :short-file "f"
   :long-file ["--file" "--exclude-from"]
   :short-pattern "ef"
   :long-pattern ["--regexp" "--file"]})

(def- pat-sed
  {:short-value "efl"
   :short-tail "i"
   :long-options ["--binary" "--debug" "--expression" "--file"
                  "--follow-symlinks" "--help" "--in-place" "--line-length"
                  "--null-data" "--posix" "--quiet" "--regexp-extended"
                  "--sandbox" "--separate" "--silent" "--unbuffered"
                  "--version"]
   :long-value ["--expression" "--file" "--line-length"]
   :long-pair []
   :short-file "f"
   :long-file ["--file"]
   :short-pattern "ef"
   :long-pattern ["--expression" "--file"]})

(def- pat-awk
  {:short-value "efvEFilW"
   :short-tail ""
   :long-options ["--assign" "--bignum" "--characters-as-bytes" "--copyright"
                  "--csv" "--debug" "--dump-variables" "--exec"
                  "--field-separator" "--file" "--gen-pot" "--help"
                  "--include" "--lint" "--lint-old" "--load"
                  "--non-decimal-data" "--no-optimize" "--optimize" "--posix"
                  "--pretty-print" "--profile" "--re-interval" "--sandbox"
                  "--source" "--trace" "--traditional" "--use-lc-numeric"
                  "--version"]
   :long-value ["--file" "--exec" "--source" "--assign"
                "--field-separator" "--include" "--load"]
   :long-pair []
   :short-file "fEi"
   :long-file ["--file" "--exec" "--include"]
   :short-pattern "efE"
   :long-pattern ["--source" "--file" "--exec"]})

(def- pat-jq
  {:short-value "fLIopw"
   :short-tail ""
   :long-options []
   :long-value ["--from-file" "--indent" "--library-path"
                "--output-format" "--input-format"]
   :long-pair ["--arg" "--argjson" "--slurpfile" "--rawfile"]
   :short-file "f"
   :long-file ["--from-file" "--slurpfile" "--rawfile"]
   :short-pattern "f"
   :long-pattern ["--from-file"]})

# Files read by grep, sed, awk, jq or yq: skip the first operand (pattern,
# script or filter) unless an option supplied it, and track file-taking flags.
(defn- pattern-reader-sources [head args]
  (def syntax (case head
                "grep" pat-grep
                "egrep" pat-grep
                "fgrep" pat-grep
                "sed" pat-sed
                "awk" pat-awk
                "gawk" pat-awk
                "jq" pat-jq
                "yq" pat-jq
                nil))
  (when syntax
    (def reads @[])
    (def operands @[])
    (var given false)
    (var opts true)
    (var skip-redir false)
    (var i 0)
    (defn take-next []
      (def v (get args i))
      (++ i)
      v)
    (while (< i (length args))
      (def w (in args i))
      (++ i)
      (cond
        skip-redir
        (set skip-redir false)
        (rd-redirection? w)
        (set skip-redir (rd-bare-redirection? w))
        (let [bare (rd-unquote w)]
          (cond
            (or (not opts) (= bare "-") (not (rd-pre? "-" bare)))
            (array/push operands w)
            (= bare "--")
            (set opts false)
            (rd-pre? "--" bare)
            (let [eq (string/find "=" bare)
                  raw-name (if eq (string/slice bare 0 eq) bare)
                  name (rd-expand-long raw-name (syntax :long-options))
                  attached (when eq (string/slice bare (+ eq 1)))]
              (when (rd-member? (syntax :long-pattern) name) (set given true))
              (def value
                (cond
                  (rd-member? (syntax :long-pair) name)
                  (do (++ i) (take-next))
                  (rd-member? (syntax :long-value) name)
                  (if (not (nil? attached)) attached (take-next))
                  nil))
              (when (and value (rd-member? (syntax :long-file) name))
                (array/push reads value)))
            (do
              (var k 1)
              (var done false)
              (while (and (not done) (< k (length bare)))
                (def ch (string/slice bare k (+ k 1)))
                (cond
                  (rd-contains? (syntax :short-tail) ch)
                  (set done true)
                  (rd-contains? (syntax :short-value) ch)
                  (do
                    (when (rd-contains? (syntax :short-pattern) ch) (set given true))
                    (def rest (string/slice bare (+ k 1)))
                    (def value (if (= rest "") (take-next) rest))
                    (when (and value (rd-contains? (syntax :short-file) ch))
                      (array/push reads value))
                    (set done true))
                  nil)
                (++ k)))))))
    (unless given
      (when (and (= head "yq")
                 (> (length operands) 0)
                 (rd-member? ["eval" "e" "eval-all" "ea"] (rd-unquote (first operands))))
        (array/remove operands 0))
      (def lone-file (and (= head "yq")
                          (= (length operands) 1)
                          (rd-contains? (rd-unquote (first operands)) "/")))
      (when (and (> (length operands) 0) (not lone-file))
        (array/remove operands 0)))
    (each op operands (array/push reads op))
    reads))

# The words of a file-reader call that name what it reads. The place a
# copy, an archive or `dd` writes to is left to the write checks.
(defn- read-sources [head args]
  (if-let [pat (pattern-reader-sources head args)]
    pat
    (do
      (def out @[])
      (var skip false)
      (var skip-redir false)
      (for i 0 (length args)
        (def w (in args i))
        (cond
          skip (set skip false)
          skip-redir (set skip-redir false)
          (rd-redirection? w) (set skip-redir (rd-bare-redirection? w))
          (let [takes (case head
                        "cp" (rd-member? ["-t" "--target-directory"] w)
                        "install" (rd-member? ["-t" "--target-directory"] w)
                        "rsync" (rd-member? ["-t" "--target-directory"] w)
                        "scp" (rd-member? ["-t" "--target-directory"] w)
                        "tar" (rd-member? ["-C" "--directory"] w)
                        "sort" (rd-member? ["-o" "--output"] w)
                        false)]
            takes) (set skip true)
          (let [write-opt (or (rd-pre? "--target-directory=" w)
                              (rd-pre? "--directory=" w)
                              (rd-pre? "--output=" w)
                              (and (= head "dd") (not (rd-pre? "if=" w))))]
            (unless write-opt (array/push out w)))))
      (when (and (rd-member? ["cp" "install" "rsync" "scp"] head)
                 (not (find |(or (= $ "-t") (rd-pre? "--target-directory" $)) args)))
        (var last-at nil)
        (eachp [j w] out (unless (rd-pre? "-" w) (set last-at j)))
        (when last-at (array/remove out last-at)))
      (when (= head "zip")
        (def first-at (find-index |(not (rd-pre? "-" $)) out))
        (when first-at (array/remove out first-at)))
      out)))

(defn- file-upload [v]
  (def body (first (string/split ";" v)))
  (def spec (rd-unquote (last (string/split "=" body))))
  (def p (cond (rd-pre? "@" spec) (string/slice spec 1)
               (rd-pre? "<" spec) (string/slice spec 1)
               nil))
  (when (and p (> (length p) 0)) p))

# Files a curl or wget call uploads. `@file` and `<file` are file reads; a
# literal data string is not.
(defn- upload-files [head args]
  (def flags (if (= head "wget")
               ["--post-file" "--body-file"]
               ["--upload-file" "-T" "-d" "--data" "--data-ascii" "--data-binary"
                "--data-urlencode" "--json" "-F" "--form"]))
  (def out @[])
  (var i 0)
  (while (< i (length args))
    (def a (in args i))
    (if (rd-member? flags a)
      (do
        (when (< (+ i 1) (length args))
          (def v (in args (+ i 1)))
          (if (or (= head "wget") (rd-member? ["-T" "--upload-file"] a))
            (array/push out (string/triml v "@"))
            (when-let [p (file-upload v)] (array/push out p))))
        (+= i 2))
      (do
        (if (= head "curl")
          (let [v (some |(when (rd-pre? $ a) (string/slice a (length $)))
                        ["--data=" "--data-ascii=" "--data-binary=" "--data-urlencode=" "--json=" "--form=" "-d" "-F"])]
            (cond
              (and (rd-pre? "-T" a) (> (length a) 2))
              (array/push out (rd-unquote (string/triml (string/slice a 2) "@")))
              (rd-pre? "--upload-file=" a)
              (array/push out (string/triml (string/slice a 14) "@"))
              (and v (> (length v) 0))
              (when-let [p (file-upload v)] (array/push out p))))
          (cond
            (rd-pre? "--post-file=" a) (array/push out (string/slice a 12))
            (rd-pre? "--body-file=" a) (array/push out (string/slice a 12))))
        (++ i))))
  out)

(defn credential-read [argv]
  ``The credential read on the line: [:deny BY PATH], [:count BY PATH] for a
  count that prints no content, or nil.``
  (def counts @[])
  (def prefixes @[])
  (var deny nil)
  (defn note-deny [by path] (unless deny (set deny [by path])))
  (each cmd (rd-commands argv)
    (def counting (wc-count-command? cmd))
    (def prefix (head-bytes cmd))
    (var k 0)
    (while (< k (length cmd))
      (def w (in cmd k))
      (++ k)
      (def body (rd-redirection-body w))
      (when (and (rd-pre? "<" body)
                 (not (rd-pre? "<<" body))
                 (not (rd-pre? "<(" body)))
        (def inline (string/triml body "<>"))
        (def target (if (= inline "") (get cmd k "") inline))
        (when (credential-path? target)
          (cond
            counting (array/push counts ["<" target])
            (tuple? prefix) (array/push prefixes ["<" target (in prefix 1)])
            (note-deny "<" target)))))
    (def at (rd-head-at cmd))
    (when at
      (def head (rd-base (in cmd at)))
      (def args (slice cmd (+ at 1)))
      (when (rd-member? file-readers head)
        (when-let [p (find credential-path? (read-sources head args))]
          (cond
            (and counting (= head "wc")) (array/push counts [head p])
            (= head "head")
            (if (tuple? prefix)
              (array/push prefixes [head p (in prefix 1)])
              (note-deny head p))
            (note-deny head p))))
      (when (rd-member? ["curl" "wget"] head)
        (when-let [p (find credential-path? (upload-files head args))]
          (note-deny head p)))))
  (def same (fn [a b] (= (rd-unquote a) (rd-unquote b))))
  (def over (find (fn [[_ path n]]
                    (or (> n 4) (not (find (fn [[_ c]] (same c path)) counts))))
                  prefixes))
  (cond
    deny [:deny ;deny]
    over [:deny (in over 0) (in over 1)]
    (not (empty? counts)) [:count ;(first counts)]
    nil))

(defn shell-read-deny [argv]
  ``[code reason] for a credential read, nil otherwise. A count that prints no
  content is `credential-count`, which a host may publish as a warning; a
  read is `reads-credential`.``
  (def hit (credential-read argv))
  (when hit
    (def [kind by path] hit)
    (if (= kind :deny)
      [PolicyReason-pathSensitiveDeny (string "reads-credential: " by " with " path)]
      [PolicyReason-pathSensitiveDeny (string "credential-count: " by " with " path)])))

# Inline programs: an interpreter given its program as an argument, and
# whether that text names a credential store. A mention asks; it neither
# denies nor allows, since the program may only name the path.

(def- inline-flags
  {"python" "-c" "pypy" "-c" "perl" "-e" "ruby" "-e" "node" "-e" "deno" "eval"
   "bun" "-e"})

# `python3.12` is `python`: the name up to its first digit.
(defn- inline-flag [head]
  (def b (rd-base head))
  (def stem (or (get (peg/match ~(<- (any (if-not (range "09") 1))) b) 0) b))
  (get inline-flags stem))

(defn inline-program [run]
  (when-let [flag (inline-flag (in run 0))]
    (def at (find-index
              (fn [a]
                (or (= a flag)
                    (and (rd-pre? "-" flag) (rd-pre? "-" a) (not (rd-pre? "--" a))
                         (string/has-suffix? (string/slice flag 1) a))))
              run))
    (when at (get run (+ at 1)))))

(defn- mention-at? [text part]
  (var hit false)
  (var from 0)
  (while (and (not hit) from)
    (def i (string/find part text from))
    (if (nil? i)
      (set from nil)
      (let [before (if (> i 0) (string/slice text (- i 1) i) nil)
            j (+ i (length part))
            after (if (< j (length text)) (string/slice text j (+ j 1)) nil)
            before-ok (or (nil? before) (truthy? (string/find before "/~'\" (,=:\n")))
            after-ok (or (nil? after)
                         (not (peg/match ~(+ (range "az" "AZ" "09") (set "_-.")) after)))]
        (if (and before-ok after-ok) (set hit true) (set from (+ i 1))))))
  hit)

(defn- mentions-config-curlrc? [low]
  (and (rd-contains? low "curlrc")
       (or (truthy? (find |(mention-at? low (string $ "/curlrc")) curlrc-dirs))
           (and (rd-contains? low "xdg_config_home") (mention-at? low "curlrc")))))

(defn- names-store? [low]
  (or (truthy? (find |(rd-contains? low $) read-credential-paths))
      (and (rd-contains? low "/proc/") (rd-contains? low "/environ"))
      (truthy? (find |(mention-at? low $) read-credential-parts))
      (mentions-config-curlrc? low)))

# `seats.toml` or `ljos.toml` under ~/.config/ljos named, and no other store.
(defn- ljos-config-mention? [low]
  (and (rd-contains? low ".config/ljos")
       (or (rd-contains? low "seats.toml") (rd-contains? low "ljos.toml"))
       (not (names-store? (->> low
                               (string/replace-all ".config/ljos/seats.toml" " ")
                               (string/replace-all ".config/ljos/ljos.toml" " ")
                               (string/replace-all ".config/ljos/" " ")
                               (string/replace-all ".config/ljos" " "))))))

(defn mentions-credential? [code]
  ``Whether program text names a credential store. A part stands on its own,
  so `.secrets.example` and `os.environ` do not.``
  (def low (rd-lower code))
  (and (not (ljos-config-mention? low))
       (or (names-store? low) (mention-at? low ".env"))))

(defn shell-read-ask [argv]
  ``[code reason] when an inline python, perl, ruby, node, deno or bun
  program names a credential store, nil otherwise.``
  (var hit nil)
  (each cmd (rd-commands argv)
    (unless hit
      (when-let [at (rd-head-at cmd)
                 code (inline-program (slice cmd at))]
        (when (mentions-credential? code)
          (set hit [PolicyReason-highRiskPrompt "credential-mention"])))))
  hit)
