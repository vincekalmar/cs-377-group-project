#include "kernel/procstat.h"
#include "user/user.h"

#define LOW 0
#define HIGH 20
#define SHORT_RUN 20
#define LONG_RUN 150

struct result {
  int priority;
  int start;
  int finish;
};

// Keep the CPU busy for a given number of elapsed clock ticks.
static void
cpu_work(int start, int duration)
{
  volatile uint64 work = 0;
  while (uptime() - start < duration) {
    for (int i = 0; i < 10000; i++)
      work += i;
  }
}

static void
child(int priority, int duration, int ready[2], int gate[2], int results[2])
{
  char token = 'x';
  struct result r;

  close(ready[0]);
  close(gate[1]);
  close(results[0]);

  if (setpriority(priority) != 0 || write(ready[1], &token, 1) != 1)
    exit(1);
  close(ready[1]);

  // Both children set their priorities before the parent opens the gate.
  if (read(gate[0], &token, 1) != 1)
    exit(1);
  close(gate[0]);

  r.priority = priority;
  r.start = uptime();
  cpu_work(r.start, duration);
  r.finish = uptime();

  if (write(results[1], &r, sizeof(r)) != sizeof(r))
    exit(1);
  close(results[1]);
  exit(0);
}

static int
run_test(int aging)
{
  int ready[2], gate[2], results[2];
  int pids[2];
  struct result low = {0}, high = {0}, r;
  int seen_low = 0, seen_high = 0;
  char token[2] = {'x', 'x'};

  printf("\n%s test\n", aging ? "Aging" : "Priority ordering");

  if (pipe(ready) < 0 || pipe(gate) < 0 || pipe(results) < 0) {
    printf("pipe failed\n");
    exit(1);
  }

  // Create the low-priority child first to avoid favoring fork order.
  for (int i = 0; i < 2; i++) {
    pids[i] = fork();
    if (pids[i] < 0) {
      printf("fork failed\n");
      exit(1);
    }
    if (pids[i] == 0)
      child(i == 0 ? LOW : HIGH,
            i == 0 ? 2 : (aging ? LONG_RUN : SHORT_RUN),
            ready, gate, results);
  }

  close(ready[1]);
  close(gate[0]);
  close(results[1]);

  for (int i = 0; i < 2; i++) {
    if (read(ready[0], token, 1) != 1) {
      printf("child setup failed\n");
      exit(1);
    }
  }
  close(ready[0]);

  // Allow both children to block on the gate before releasing them.
  pause(2);
  int released = uptime();
  if (write(gate[1], token, 2) != 2) {
    printf("gate write failed\n");
    exit(1);
  }
  close(gate[1]);

  printf("PID\tPriority\tTurnaround\tResponse\tWaiting\tCPU\n");
  for (int i = 0; i < 2; i++) {
    struct pstats stats;
    int pid = waitstat(&stats);
    if (pid < 0) {
      printf("waitstat failed\n");
      exit(1);
    }
    printf("%d\t%d\t\t%lu\t\t%lu\t\t%lu\t%lu\n",
           pid, pid == pids[0] ? LOW : HIGH,
           stats.finished - stats.created, stats.firstRun - stats.created,
           stats.runnable, stats.running);
  }

  for (int i = 0; i < 2; i++) {
    if (read(results[0], &r, sizeof(r)) != sizeof(r)) {
      printf("missing child result\n");
      exit(1);
    }
    if (r.priority == LOW) {
      low = r;
      seen_low = 1;
    } else if (r.priority == HIGH) {
      high = r;
      seen_high = 1;
    }
  }
  close(results[0]);

  if (!seen_low || !seen_high) {
    printf("missing priority result\n");
    return 0;
  }

  printf("Priority\tWork start\tWork finish (ticks after release)\n");
  printf("%d\t\t%d\t\t%d\n", HIGH, high.start - released,
         high.finish - released);
  printf("%d\t\t%d\t\t%d\n", LOW, low.start - released,
         low.finish - released);

  // In the short run, high priority finishes before low begins.
  // In the long run, low priority must run while high is still active.
  int passed = high.start <= low.start &&
               (aging ? low.start < high.finish : high.finish <= low.start);
  printf("%s: %s\n", aging ? "Aging" : "Priority ordering",
         passed ? "PASS" : "FAIL");
  return passed;
}

int
main(void)
{
  // Check both endpoints and reject values outside the allowed range.
  int bounds_ok = setpriority(LOW) == 0 && setpriority(HIGH) == 0 &&
                  setpriority(-1) == -1 && setpriority(21) == -1;
  printf("setpriority bounds: %s\n", bounds_ok ? "PASS" : "FAIL");
  if (!bounds_ok)
    exit(1);

  int priority_ok = run_test(0);
  int aging_ok = run_test(1);
  int passed = priority_ok && aging_ok;
  printf("\nPriority scheduler tests: %s\n", passed ? "PASS" : "FAIL");
  exit(passed ? 0 : 1);
}
