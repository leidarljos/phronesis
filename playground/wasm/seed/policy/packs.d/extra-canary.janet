# Playground multipack demo pack (not product).
# Cap'n ShellView in → Cap'n PolicyDecision out (same contract as product packs).
# Deny when any argv element contains "multipack-demo"; otherwise allow so
# product shell.janet remains the interesting path for normal fixtures.

(defn- decide [decision code reason]
  (capnp/build-message 1 2
                       @[[:u16 0 decision]
                         [:u16 2 code]
                         [:text 0 reason]]))

(defn- read-argv [root]
  (def lp (capnp/getp root shell-view-argv-ptr))
  (def n (capnp/list-len lp))
  (def out @[])
  (var i 0)
  (while (< i n)
    (array/push out (capnp/list-get-text lp i))
    (set i (+ i 1)))
  out)

(defn shell-check
  ``Extra multipack pack: deny argv containing multipack-demo.``
  [buf]
  (def msg (capnp/message-from-buffer buf))
  (def root (capnp/root msg))
  (def argv (read-argv root))
  (var hit false)
  (each a argv
    (when (and (string? a) (string/find "multipack-demo" a))
      (set hit true)))
  (if hit
    (decide Decision-deny PolicyReason-shellDangerousRunner
            "multipack-demo canary")
    (decide Decision-allow PolicyReason-shellExecAllow
            "multipack extra allow")))
