#include "kernel/types.h"
#include "kernel/procstat.h"
#include "user/user.h"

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

static void cpu_work(uint64 iterations) {
  volatile uint64 result = 0;
  for (uint64 i = 0; i < iterations; i++) {
    result += (i & 7);
  }
}

static void run_child(int multiplier, int io, int ready[2],
                      int gate[2], int results[2]) {
  char token = 'x';
  struct work_result r;
  uint64 iterations = (uint64)BASE_ITERATIONS * multiplier;

  close(ready[0]);
  close(gate[1]);
  close(results[0]);

  // wait until all children have been created
  if (write(ready[1], &token, 1) != 1)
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
      cpu_work(iterations / BURSTS);
      if (i < BURSTS - 1)
        pause(IO_TICKS);
    }
  } else {
    cpu_work(iterations);
  }
  r.finished = uptime();

  if (write(results[1], &r, sizeof(r)) != sizeof(r))
    exit(1);
  close(results[1]);
  exit(0);
}

static int run_test(char *mode, int trial, int children, int mixed) {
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
    int multiplier = mixed ? (i / 2) % 3 + 1 : i % 3 + 1;
    int io = mixed && i % 2 == 1;
    int pid = fork();
    if (pid < 0) {
      printf("fork failed\n");
      return -1;
    }
    if (pid == 0)
      run_child(multiplier, io, ready, gate, results);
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

  // printing resutls
  for (int i = 0; i < children; i++) {
    int multiplier = mixed ? (i / 2) % 3 + 1 : i % 3 + 1;
    int io = mixed && i % 2 == 1;
    uint64 turnaround = stats[i].finished - stats[i].created;
    uint64 response = stats[i].firstRun - stats[i].created;

    printf("%s,%d,%d,%s,%d,%d,%lu,%lu,%lu,%lu,%d,%d\n",
           mode, trial, i + 1, io ? "io" : "cpu", multiplier, pids[i],
           turnaround, response, stats[i].runnable, stats[i].running,
           work[i].finished - released, work[i].started - released);
  }
  return 0;
}

int main(int argc, char **argv) {
  char *mode = argc > 1 ? argv[1] : "cpu";
  int runs = argc > 2 ? atoi(argv[2]) : DEFAULT_RUNS;
  int children, mixed;

  if (strcmp(mode, "cpu") == 0) {
    children = 3;
    mixed = 0;
  } else if (strcmp(mode, "mixed") == 0) {
    children = 6;
    mixed = 1;
  } else if (strcmp(mode, "stress") == 0) {
    children = MAX_CHILDREN;
    mixed = 1;
  } else {
    printf("usage: schedtest [cpu|mixed|stress] [runs]\n");
    exit(1);
  }
  if (runs < 1 || argc > 3) {
    printf("usage: schedtest [cpu|mixed|stress] [runs]\n");
    exit(1);
  }

  printf("mode,trial,job,type,multiplier,pid,turnaround,response,waiting,cpu,work_turnaround,work_response\n");
  for (int trial = 1; trial <= runs; trial++) {
    if (run_test(mode, trial, children, mixed) < 0)
      exit(1);
  }
  exit(0);
}
