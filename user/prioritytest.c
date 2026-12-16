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

#define MAX_CHILDREN 12
#define BASE_ITERATIONS 200000000
#define BURSTS 5
#define IO_TICKS 3
#define DEFAULT_RUNS 10

struct work_result {
  int pid;
  int started;
  int finished;
};

static void stress_cpu_work(uint64 iterations) {
  volatile uint64 result = 0;
  for (uint64 i = 0; i < iterations; i++) {
    result += (i & 7);
  }
}

static void stress_child(int priority, int multiplier, int io, int ready[2],
                      int gate[2], int results[2]) {
  char token = 'x';
  struct work_result r;
  uint64 iterations = (uint64)BASE_ITERATIONS * multiplier;

  close(ready[0]);
  close(gate[1]);
  close(results[0]);

  // wait until children have been created
  if (setpriority(priority) != 0 || write(ready[1], &token, 1) != 1)
    exit(1);
  close(ready[1]);
  if (read(gate[0], &token, 1) != 1)
    exit(1);
  close(gate[0]);

  r.pid = getpid();
  r.started = uptime();
  if (io) {
    // simulating io bound behavior with cpu bursts
    for (int i = 0; i < BURSTS; i++) {
      stress_cpu_work(iterations / BURSTS);
      if (i < BURSTS - 1)
        pause(IO_TICKS);
    }
  } else {
    stress_cpu_work(iterations);
  }
  r.finished = uptime();

  if (write(results[1], &r, sizeof(r)) != sizeof(r))
    exit(1);
  close(results[1]);
  exit(0);
}

// rotating priorties
static int job_priority(int i, int trial) {
  return 10 * (((i / 2) + (i / 6) + trial - 1) % 3);
}

static int run_stress_test(int trial) {
  int children = MAX_CHILDREN;
  int pids[MAX_CHILDREN];
  struct pstats stats[MAX_CHILDREN];
  struct work_result work[MAX_CHILDREN];
  int ready[2], gate[2], results[2];
  char tokens[MAX_CHILDREN];

  if (pipe(ready) < 0 || pipe(gate) < 0 || pipe(results) < 0) {
    printf("pipe failed\n");
    return -1;
  }

  for (int i = 0; i < children; i++) {
    // mixing workloads pair cpu bound and slepeing jobs
    int multiplier = (i / 2) % 3 + 1;
    int io = i % 2 == 1;
    int pid = fork();
    if (pid < 0) {
      printf("fork failed\n");
      return -1;
    }
    if (pid == 0)
      stress_child(job_priority(i, trial), multiplier, io, ready, gate, results);
    pids[i] = pid;
    tokens[i] = 'x';
  }

  close(ready[1]);
  close(gate[0]);
  close(results[1]);

  for (int i = 0; i < children; i++) {
    char token;
    if (read(ready[0], &token, 1) != 1) {
      printf("child setup failed\n");
      return -1;
    }
  }
  close(ready[0]);
  pause(2);

  int released = uptime();
  if (write(gate[1], tokens, children) != children) {
    printf("gate write failed\n");
    return -1;
  }
  close(gate[1]);

  // storing metrics
  for (int i = 0; i < children; i++) {
    struct pstats st;
    int pid = waitstat(&st);
    int j;
    for (j = 0; j < children; j++) {
      if (pids[j] == pid)
        break;
    }
    if (pid < 0 || j == children) {
      printf("waitstat failed\n");
      return -1;
    }
    stats[j] = st;
  }

  for (int i = 0; i < children; i++) {
    struct work_result r;
    if (read(results[0], &r, sizeof(r)) != sizeof(r)) {
      printf("missing child result\n");
      return -1;
    }
    int j;
    for (j = 0; j < children; j++) {
      if (pids[j] == r.pid)
        break;
    }
    if (j == children) {
      printf("unexpected child result\n");
      return -1;
    }
    work[j] = r;
  }
  close(results[0]);

  // print results
  for (int i = 0; i < children; i++) {
    int multiplier = (i / 2) % 3 + 1;
    int io = i % 2 == 1;
    uint64 turnaround = stats[i].finished - stats[i].created;
    uint64 response = stats[i].firstRun - stats[i].created;

    printf("stress,%d,%d,%s,%d,%d,%lu,%lu,%lu,%lu,%d,%d,%d\n",
           trial, i + 1, io ? "io" : "cpu", multiplier, pids[i],
           turnaround, response, stats[i].runnable, stats[i].running,
           work[i].finished - released, work[i].started - released,
           job_priority(i, trial));
  }
  return 0;
}

int
main(int argc, char **argv)
{
  int runs = argc > 2 ? atoi(argv[2]) : DEFAULT_RUNS;
  if (argc > 3 || (argc > 1 && (runs < 1 ||
      (strcmp(argv[1], "stress") != 0 && strcmp(argv[1], "aging") != 0)))) {
    printf("usage: prioritytest [stress|aging] [runs]\n");
    exit(1);
  }

  if (argc > 1 && strcmp(argv[1], "stress") == 0) {
    printf("mode,trial,job,type,multiplier,pid,turnaround,response,waiting,cpu,work_turnaround,work_response,priority\n");
    for (int trial = 1; trial <= runs; trial++) {
      if (run_stress_test(trial) < 0)
        exit(1);
    }
    exit(0);
  }

  // Check both endpoints and reject values outside the allowed range.
  int bounds_ok = setpriority(LOW) == 0 && setpriority(HIGH) == 0 &&
                  setpriority(-1) == -1 && setpriority(21) == -1;
  printf("setpriority bounds: %s\n", bounds_ok ? "PASS" : "FAIL");
  if (!bounds_ok)
    exit(1);

  if (argc > 1 && strcmp(argv[1], "aging") == 0) {
    int passed = 0;
    for (int trial = 1; trial <= runs; trial++) {
      printf("Aging trial %d\n", trial);
      passed += run_test(1);
    }
    printf("Aging trials passed: %d/%d\n", passed, runs);
    exit(passed == runs ? 0 : 1);
  }

  int priority_ok = run_test(0);
  int aging_ok = run_test(1);
  int passed = priority_ok && aging_ok;
  printf("\nPriority scheduler tests: %s\n", passed ? "PASS" : "FAIL");
  exit(passed ? 0 : 1);
}
