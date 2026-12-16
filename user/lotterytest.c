#include "kernel/types.h"
#include "kernel/procstat.h"
#include "user/user.h"


#define N 3
#define NALLOC 3
#define NDUR 3
#define DEFAULT_RUNS 10

static int allocs[NALLOC][N] = {{10, 10, 10}, {10, 20, 70}, {5, 15, 80}};
static int durations[NDUR] = {50, 200, 500};   // ~10 ticks/sec

static int run_test(int a, int ticks, int trial) {
  int *tix = allocs[a];
  int pids[N];
  uint64 cpu[N];

  // children get tickets on fork, so reset first
  settickets(10);
  for (int i = 0; i < N; i++) {
    int pid = fork();
    if (pid < 0) {
      printf("fork failed\n");
      return -1;
    }
    if (pid == 0) {
      settickets(tix[i]);
      for (;;);              // burn CPU
    }
    pids[i] = pid;
  }

  // parent, make sure it wins lottery quickly on wakeup
  settickets(1000);
  pause(ticks);

  for (int i = 0; i < N; i++)
    kill(pids[i]);

  // collect child stats
  uint64 total = 0;
  for (int i = 0; i < N; i++) {
    struct pstats st;
    int pid = waitstat(&st);
    if (pid < 0) {
      printf("waitstat failed\n");
      return -1;
    }
    for (int j = 0; j < N; j++)
      if (pids[j] == pid) cpu[j] = st.running;
    total += st.running;
  }
  if (total == 0) total = 1;

  int tixsum = 0;
  for (int i = 0; i < N; i++) tixsum += tix[i];

  // shares split
  for (int i = 0; i < N; i++) {
    int obs = (int)(cpu[i] * 1000 / total);
    int exp = tix[i] * 1000 / tixsum;
    printf("%d-%d-%d,%d,%d,%d,%d,%lu,%d,%d\n",
           tix[0], tix[1], tix[2], ticks, trial, i + 1,
           tix[i], cpu[i], obs, exp);
  }
  return 0;
}

int main(int argc, char **argv) {
  int runs = argc > 1 ? atoi(argv[1]) : DEFAULT_RUNS;

  if (runs < 1 || argc > 2) {
    printf("usage: lotterytest [runs]\n");
    exit(1);
  }

  printf("alloc,duration,trial,job,tickets,cpu_ticks,observed_permille,expected_permille\n");
  for (int trial = 1; trial <= runs; trial++)
    for (int a = 0; a < NALLOC; a++)
      for (int d = 0; d < NDUR; d++)
        if (run_test(a, durations[d], trial) < 0)
          exit(1);
  exit(0);
}
