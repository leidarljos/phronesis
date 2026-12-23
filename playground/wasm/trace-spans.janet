# Playground trace build only. Marks the argv words a refusal turned on, so
# the page can highlight them. It loads after the law in policy/lib and
# wraps two of its entries without changing what they answer.

(def- shell-danger shell-danger-deny)
(def- shell-secret shell-secret-deny)

(defn- mark-argv [name hit argv role-of]
  (trace-begin :pack :match name (in hit 1))
  (eachp [i word] argv
    (when-let [role (role-of word)]
      (trace-span-argv i role)))
  (trace-commit (in hit 0)))

(defn- fetch-or-shell [word]
  (def b (argv-base word))
  (cond
    (member? fetchers b) "fetch"
    (member? shells b) "shell"))

(defn shell-danger-deny [argv]
  (def hit (shell-danger argv))
  (when hit
    (mark-argv "shell-danger-deny" hit argv
               (if (= (in hit 0) PolicyReason-shellRemoteExec)
                 fetch-or-shell
                 (fn [_] nil))))
  hit)

(defn shell-secret-deny [argv]
  (def hit (shell-secret argv))
  (when hit
    (mark-argv "shell-secret-deny" hit argv
               (fn [word] (when (secret-token? word) "secret"))))
  hit)
