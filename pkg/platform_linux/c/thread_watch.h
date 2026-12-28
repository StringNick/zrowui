// Thread-exit notification (H2 step 3a). Plain pthread: a thread-specific value whose destructor
// runs on the exiting thread, however the thread ends (return, process.exit() in a Bun Worker,
// uncaught error, terminate). Not a lifecycle policy: it only reports "this thread is gone".
#ifndef ZROWUI_THREAD_WATCH_H
#define ZROWUI_THREAD_WATCH_H

typedef void (*zl_thread_exit_fn)(void *token);

// Calling thread. Registers `fn(token)` to run once when the calling thread exits.
// Returns 0, 1 if this thread already has a registration (nothing changed), -1 on resource failure.
int zl_thread_watch(void *token, zl_thread_exit_fn fn);

// Calling thread. Ends the calling thread's registration as its exit would: removes it, then runs `fn(token)` here
// (zl_thread_watch_matches is 0 during the call, as at a real exit). For a Worker that shares its thread with other code and ends
// before the thread does (the Blisk inline Worker). Returns 0, 1 if the calling thread has no registration (nothing ran).
int zl_thread_unwatch(void);

// Calling thread only; compares opaque values, never dereferences token. Not signal-safe.
// The caller must independently hold the context live; this is not an incarnation check.
__attribute__((visibility("hidden"))) int zl_thread_watch_matches(const void *token);

#endif
