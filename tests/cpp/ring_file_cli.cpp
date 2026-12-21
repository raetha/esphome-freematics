// Drives components/file_queue/ring_file.h for tests/test_file_queue.py.
//
//   ring_file_cli <path> <record size> <format> <capacity> <op>...
//
// Records are record-size bytes, each filled with one byte value. Ops:
//   push:<v>      add a record of byte v; prints "push ok" or "push no"
//   pop:<n>       remove n records; prints "pop ok"
//   read:<i>:<n>  print the byte values of n records from the i-th oldest, or "read no"
//   size          print the record count
//   sync          sync to the disk; prints "sync ok", "sync no", and whether it was dirty
// Through pending_ops.h, as the writer task uses it (room for 3 changes):
//   qpush:<v>     queue a push; prints "qpush ok" or "qpush no"
//   qpop:<n>      queue a pop; prints "qpop ok" or "qpop no"
//   qsize         the size once everything queued is written, and "idle" or "busy"
//   apply         apply what's queued to the file; prints "apply <n>" (-1: the file refused one)
//   qread:<i>:<n> ask for n records from the i-th oldest without waiting; prints their
//                 byte values, "qread wait" (asked, or not read yet) or "qread no"
//   serve         what the writer does: apply, then serve a read asked before it;
//                 prints "serve <applied> asked" or "serve <applied>"
// The first line printed is how the file was opened.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "pending_ops.h"
#include "ring_file.h"

int main(int argc, char **argv) {
  if (argc < 5)
    return 2;
  auto record_size = static_cast<uint16_t>(atoi(argv[2]));
  auto format = static_cast<uint16_t>(atoi(argv[3]));
  auto capacity = static_cast<uint32_t>(atoi(argv[4]));
  ringfile::RingFile q;
  static const char *const NAMES[] = {"loaded", "created", "replaced", "failed"};
  printf("%s\n", NAMES[static_cast<int>(q.open(argv[1], record_size, format, capacity))]);
  std::vector<uint8_t> rec(record_size);
  ringfile::PendingOps pending;
  pending.init(record_size, 3, q.size(), q.capacity());
  for (int i = 5; i < argc; i++) {
    const char *op = argv[i];
    if (strncmp(op, "push:", 5) == 0) {
      memset(rec.data(), atoi(op + 5), rec.size());
      printf("push %s\n", q.push(rec.data()) ? "ok" : "no");
    } else if (strncmp(op, "pop:", 4) == 0) {
      printf("pop %s\n", q.pop(atoi(op + 4)) ? "ok" : "no");
    } else if (strncmp(op, "read:", 5) == 0) {
      unsigned first = 0, n = 0;
      if (sscanf(op + 5, "%u:%u", &first, &n) != 2)
        return 2;
      std::vector<uint8_t> out(size_t(n) * record_size);
      if (!q.read(first, n, out.data())) {
        printf("read no\n");
        continue;
      }
      printf("read");
      for (unsigned r = 0; r < n; r++) {
        bool same = true;
        for (unsigned b = 0; b < record_size; b++)
          same = same && out[size_t(r) * record_size + b] == out[size_t(r) * record_size];
        printf(same ? " %u" : " ?", out[size_t(r) * record_size]);
      }
      printf("\n");
    } else if (strcmp(op, "sync") == 0) {
      bool was_dirty = q.dirty();
      printf("sync %s%s\n", q.sync() ? "ok" : "no", was_dirty ? " (dirty)" : "");
    } else if (strncmp(op, "qpush:", 6) == 0) {
      memset(rec.data(), atoi(op + 6), rec.size());
      printf("qpush %s\n", pending.push(rec.data()) ? "ok" : "no");
    } else if (strncmp(op, "qpop:", 5) == 0) {
      printf("qpop %s\n", pending.pop(atoi(op + 5)) ? "ok" : "no");
    } else if (strcmp(op, "qsize") == 0) {
      printf("qsize %u %s\n", static_cast<unsigned>(pending.size()), pending.idle() ? "idle" : "busy");
    } else if (strncmp(op, "qread:", 6) == 0) {
      unsigned first = 0, n = 0;
      if (sscanf(op + 6, "%u:%u", &first, &n) != 2)
        return 2;
      std::vector<uint8_t> out(size_t(n) * record_size + 1);
      int got = pending.read(first, n, out.data());
      if (got <= 0) {
        printf(got == 0 ? "qread wait\n" : "qread no\n");
        continue;
      }
      printf("qread");
      for (unsigned r = 0; r < n; r++)
        printf(" %u", out[size_t(r) * record_size]);
      printf("\n");
    } else if (strcmp(op, "serve") == 0) {
      bool asked = pending.read_asked();
      int applied = pending.apply(q);
      if (asked && !pending.serve_read(q))
        return 3;
      printf("serve %d%s\n", applied, asked ? " asked" : "");
    } else if (strcmp(op, "apply") == 0) {
      printf("apply %d\n", pending.apply(q));
    } else if (strcmp(op, "size") == 0) {
      printf("size %u\n", static_cast<unsigned>(q.size()));
    } else {
      return 2;
    }
  }
  return 0;
}
