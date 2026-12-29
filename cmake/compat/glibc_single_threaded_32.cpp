// Link-time glibc compatibility for 32-bit extensions with static libstdc++.
//
// The Debian 12 build image ships a 32-bit libstdc++.a (GCC 12) built against
// glibc 2.36. Its __cxa_guard_acquire/release and std::logic_error COW-string
// reference-count code read the glibc-internal variable
// __libc_single_threaded (introduced in GLIBC_2.32, exported as an OBJECT
// symbol). The L4D2 32-bit artifact must stay within the GLIBC_2.31 ceiling,
// where that variable does not exist.
//
// A hidden definition with value 0 resolves those references inside the
// extension only (never exported from the .so) and makes libstdc++ take its
// conservative multi-threaded atomic/locking paths instead of the
// single-threaded fast path. That is safe for the extension's threaded
// runtime and removes the GLIBC_2.32 dependency.

extern "C" {
__attribute__((visibility("hidden"))) unsigned char __libc_single_threaded = 0;
}
