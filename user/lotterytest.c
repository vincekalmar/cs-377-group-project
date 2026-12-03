#include "kernel/types.h"
#include "kernel/procstat.h"
#include "user/user.h"


#define N 3
#define RUN_TICKS 500   // ~50s on QEMU


int main(void) {
  int tix[N] = {10, 20, 70};
  int pids[N];
  uint64 cpu[N];

  for (int i = 0; i < N; i++) {
    int pid = fork();
    if (pid < 0) {
      printf("fork failed\n");
      exit(1);
    }
    if (pid == 0) {
      settickets(tix[i]);
      for (;;);              // burn CPU
    }
    pids[i] = pid;
  }

  // parent, make sure it wins lottery quickly on wakeup
  settickets(100000);
  pause(RUN_TICKS);

  for (int i = 0; i < N; i++)
    kill(pids[i]);

  // collect child stats, waitstat returns child that exits first
  uint64 total = 0;
  for (int i = 0; i < N; i++) {
    struct pstats st;
    int pid = waitstat(&st);
    if (pid < 0) {
      printf("waitstat failed\n");
      exit(1);
    }
    for (int j = 0; j < N; j++)
      if (pids[j] == pid) cpu[j] = st.running;
    total += st.running;
  }

  int tixsum = 0;
  for (int i = 0; i < N; i++) tixsum += tix[i];

  printf("tickets\tcpu_ticks\tobserved\texpected\n");
  for (int i = 0; i < N; i++) {
    int obs = (int)(cpu[i] * 1000 / total);
    int exp = tix[i] * 1000 / tixsum;
    printf("%d\t%lu\t\t%d.%d%%\t\t%d.%d%%\n",
           tix[i], cpu[i], obs / 10, obs % 10, exp / 10, exp % 10);
  }
  exit(0);
}