/* SPDX-License-Identifier: Apache-2.0 */

#include <nuttx/config.h>
#include <nuttx/clock.h>
#include <nuttx/sched.h>
#include <arch/board/board.h>

#include <errno.h>
#include <inttypes.h>
#include <malloc.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define ROUNDS       128
#define PERIOD_NS    20000000L
#define WORKERS      8
#define SLOTS        6
#define CLASSES      10
#define LIVE_LIMIT   (24 * 1024)
#define COPY_SIZE    4096
#define COPIES       4096

/* DWT timestamps measure short, awake intervals only. Use SysTick for wall
 * time: DWT may stop at WFI and its 32-bit counter wraps in about 9 s.
 */

#define CYCLES_PER_US (BK7258_BOARD_CORE_HZ / 1000000u)

static uint32_t cycles(void)
{
  return (uint32_t)perf_gettime();
}

static uint32_t wall_us(void)
{
  return (uint32_t)clock_systime_ticks() * USEC_PER_TICK;
}

static int check_clock(void)
{
  uint32_t prev = cycles();
  uint32_t step = UINT32_MAX;

  for (int i = 0; i < 256; i++)
    {
      uint32_t now = cycles();
      uint32_t d = now - prev;
      if (d && d < step)
        {
          step = d;
        }

      prev = now;
    }

  printf("PERF,clock,min_read_step,%" PRIu32 ",cycles,reads=256\n", step);
  if (perf_getfreq() != BK7258_BOARD_CORE_HZ || step > 100 * CYCLES_PER_US)
    {
      return ERANGE;
    }

  /* Start on a fresh system tick and spin through ten ticks. No WFI. */
  uint32_t start = wall_us();
  while (wall_us() == start)
    {
    }

  start = wall_us();
  uint32_t first = cycles();
  while (wall_us() - start < 100000)
    {
    }

  uint32_t span = (cycles() - first) / CYCLES_PER_US;
  printf("PERF,clock,busy_reference,%" PRIu32 ",us,systick_window_us=100000\n", span);
  if (span < 95000 || span > 105000)
    {
      return ERANGE;
    }

  return 0;
}

static int boot(void)
{
  uint32_t us = bk7258_first_prompt_us();
  if (us == 0)
    {
      return ENODATA;
    }

  printf("PERF,boot,ap_to_prompt,%" PRIu32 ".%03" PRIu32
         ",ms,systick_start_to_first_prompt_tx\n", us / 1000, us % 1000);
  return 0;
}

static int compare(const void *a, const void *b)
{
  uint32_t x = *(const uint32_t *)a;
  uint32_t y = *(const uint32_t *)b;
  return (x > y) - (x < y);
}

static void latency(const char *name, uint32_t *v, unsigned n, int workers)
{
  uint64_t total = 0;
  for (unsigned i = 0; i < n; i++)
    {
      total += v[i];
    }

  qsort(v, n, sizeof(*v), compare);
  uint64_t mean = total * 1000 / n;
  printf("PERF,sched,%s_mean,%" PRIu64 ".%03u,us,workers=%d;n=%u\n",
         name, mean / 1000, (unsigned)(mean % 1000), workers, n);
  printf("PERF,sched,%s_p99,%" PRIu32 ",us,workers=%d;n=%u\n",
         name, v[(99 * n + 99) / 100 - 1], workers, n);
  printf("PERF,sched,%s_max,%" PRIu32 ",us,workers=%d;n=%u\n",
         name, v[n - 1], workers, n);
}

struct worker
{
  pthread_t tid;
  sem_t go;
  sem_t *done;
  uint32_t sent;
  uint32_t *sample;
  bool stop;
  int error;
};

static int take(sem_t *s)
{
  int ret;
  do
    {
      ret = sem_wait(s);
    }
  while (ret < 0 && errno == EINTR);
  return ret < 0 ? errno : 0;
}

static void *receiver(void *arg)
{
  struct worker *w = arg;
  uint32_t *dst = w->sample;
  sem_post(w->done);
  for (;;)
    {
      w->error = take(&w->go);
      uint32_t ran = cycles();
      if (w->error || w->stop)
        {
          if (w->error)
            {
              sem_post(w->done);
            }

          return NULL;
        }

      *dst++ = (ran - w->sent) / CYCLES_PER_US;
      sem_post(w->done);
    }
}

/* The periodic task releases the whole group every 20 ms. On this single
 * core, sched_lock makes all receivers runnable before any can drain the
 * batch. The timestamp is immediately before each individual sem_post;
 * the ACK is after the receiver's timestamp. The two series distinguish
 * ready-to-run latency from the periodic task's own deadline lateness.
 */

static int sched_case(int count)
{
  struct worker w[WORKERS] = {0};
  uint32_t late[ROUNDS];
  uint32_t *samples = calloc(count * ROUNDS, sizeof(*samples));
  pthread_attr_t attr;
  struct timespec next;
  sem_t done;
  int started = 0;
  int ret;

  if (!samples)
    {
      return ENOMEM;
    }

  if (sem_init(&done, 0, 0) < 0)
    {
      ret = errno;
      goto out;
    }

  ret = pthread_attr_init(&attr);
  if (ret)
    {
      goto destroy_sem;
    }

  ret = pthread_attr_setstacksize(&attr, 1536);
  while (!ret && started < count)
    {
      struct worker *p = &w[started];
      p->done = &done;
      p->sample = samples + started * ROUNDS;
      if (sem_init(&p->go, 0, 0) < 0)
        {
          ret = errno;
          break;
        }

      ret = pthread_create(&p->tid, &attr, receiver, p);
      if (ret)
        {
          sem_destroy(&p->go);
          break;
        }

      started++;
    }

  pthread_attr_destroy(&attr);
  for (int i = 0; !ret && i < started; i++)
    {
      ret = take(&done);
    }

  if (!ret && clock_gettime(CLOCK_MONOTONIC, &next) < 0)
    {
      ret = errno;
    }
  else if (!ret)
    {
      /* Same phase against the 10 ms RTOS tick on every invocation.
       * Half a tick avoids ambiguity at an exact timer interrupt.
       */
      next.tv_nsec = next.tv_nsec / PERIOD_NS * PERIOD_NS +
                     (USEC_PER_TICK * 1000L) / 2;
    }

  for (int round = 0; !ret && round < ROUNDS; round++)
    {
      struct timespec ran;
      next.tv_nsec += PERIOD_NS;
      if (next.tv_nsec >= 1000000000L)
        {
          next.tv_sec++;
          next.tv_nsec -= 1000000000L;
        }

      do
        {
          ret = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
        }
      while (ret == EINTR);
      if (ret || clock_gettime(CLOCK_MONOTONIC, &ran) < 0)
        {
          ret = ret > 0 ? ret : errno;
          break;
        }

      int64_t ns = (int64_t)(ran.tv_sec - next.tv_sec) * 1000000000 +
                   ran.tv_nsec - next.tv_nsec;
      late[round] = ns > 0 ? (uint32_t)(ns / 1000) : 0;
      sched_lock();
      for (int i = 0; i < count; i++)
        {
          w[i].sent = cycles();
          sem_post(&w[i].go);
        }

      sched_unlock();
      for (int i = 0; !ret && i < count; i++)
        {
          ret = take(&done);
        }

      for (int i = 0; !ret && i < count; i++)
        {
          ret = w[i].error;
        }
    }

  for (int i = 0; i < started; i++)
    {
      w[i].stop = true;
      sem_post(&w[i].go);
      pthread_join(w[i].tid, NULL);
      sem_destroy(&w[i].go);
    }

  if (!ret)
    {
      latency("wake", samples, count * ROUNDS, count);
      latency("period_late", late, ROUNDS, count);
    }

destroy_sem:
  sem_destroy(&done);
out:
  free(samples);
  return ret;
}

static int schedule(void)
{
  for (int n = 1; n <= WORKERS; n *= 2)
    {
      int ret = sched_case(n);
      if (ret)
        {
          return ret;
        }
    }

  return 0;
}

static int copy(void)
{
  uint8_t *src = malloc(COPY_SIZE);
  uint8_t *dst = calloc(1, COPY_SIZE);
  void *(*volatile transfer)(void *, const void *, size_t) = memcpy;
  int ret = ENOMEM;
  if (src && dst)
    {
      for (unsigned i = 0; i < COPY_SIZE; i++)
        {
          src[i] = (uint8_t)(i ^ (i >> 5));
        }

      uint64_t total = 0;
      for (int i = 0; i < COPIES; i += 16)
        {
          uint32_t start = cycles();
          for (int j = 0; j < 16; j++)
            {
              transfer(dst, src, COPY_SIZE);
            }

          total += (uint32_t)(cycles() - start);
        }

      uint64_t elapsed = total / CYCLES_PER_US;
      if (elapsed && !memcmp(dst, src, COPY_SIZE))
        {
          /* bytes/us is decimal MB/s. */
          uint32_t rate = (uint64_t)COPY_SIZE * COPIES * 1000 / elapsed;
          printf("PERF,copy,bandwidth,%" PRIu32 ".%03" PRIu32
                 ",MB/s,sram_to_sram;bytes=%u;copies=%u\n",
                 rate / 1000, rate % 1000, COPY_SIZE, COPIES);
          printf("PERF,copy,tested,0,bool,sram_to_psram;unverified\n");
          printf("PERF,copy,tested,0,bool,psram_to_psram;unverified\n");
          ret = 0;
        }
      else
        {
          ret = EIO;
        }
    }

  free(dst);
  free(src);
  return ret;
}

struct slot
{
  uint8_t *p;
  unsigned size;
  uint8_t tag;
};

static int release(struct slot *s)
{
  int ret = 0;
  for (unsigned i = 0; i < s->size; i++)
    {
      if (s->p[i] != s->tag)
        {
          ret = EIO;
          break;
        }
    }

  free(s->p);
  s->p = NULL;
  s->size = 0;
  return ret;
}

static uint32_t random_word(uint32_t *seed)
{
  *seed ^= *seed << 13;
  *seed ^= *seed >> 17;
  *seed ^= *seed << 5;
  return *seed;
}

static void heap_point(uint32_t elapsed, const char *phase)
{
  printf("PERF,mem,max_free,%u,B,t_ms=%" PRIu32 ";phase=%s\n",
         mallinfo().mxordblk, elapsed / 1000, phase);
  fflush(stdout);
}

static int memory(unsigned seconds)
{
  struct slot slots[SLOTS] = {0};
  uint64_t sum[CLASSES] = {0};
  uint32_t n[CLASSES] = {0};
  uint32_t peak[CLASSES] = {0};
  uint32_t seed = 7258;
  unsigned live = 0;
  uint32_t next = 60000000;
  int ret = 0;
  uint32_t start = wall_us();
  uint32_t elapsed;
  heap_point(0, "start");
  do
    {
      for (int i = 0; i < 64 && !ret; i++)
        {
          struct slot *s = &slots[random_word(&seed) % SLOTS];
          unsigned k = random_word(&seed) % CLASSES;
          unsigned size = 16u << k;
          live -= s->size;
          ret = release(s);
          if (ret)
            {
              break;
            }

          if (live == LIVE_LIMIT)
            {
              continue;
            }

          while (live + size > LIVE_LIMIT)
            {
              k--;
              size >>= 1;
            }

          uint32_t t = cycles();
          s->p = malloc(size);
          uint32_t cost = cycles() - t;
          if (!s->p)
            {
              ret = ENOMEM;
              break;
            }

          n[k]++;
          sum[k] += cost;
          if (cost > peak[k])
            {
              peak[k] = cost;
            }

          live += size;
          s->size = size;
          s->tag = random_word(&seed);
          memset(s->p, s->tag, size);
        }

      elapsed = wall_us() - start;
      if (elapsed >= next)
        {
          heap_point(elapsed, "loaded");
          next += 60000000;
        }
    }
  while (!ret && elapsed < seconds * 1000000u);

  for (int i = 0; i < SLOTS; i++)
    {
      int err = release(&slots[i]);
      if (!ret)
        {
          ret = err;
        }
    }

  heap_point(elapsed, "released");
  for (int k = 0; !ret && k < CLASSES; k++)
    {
      if (!n[k])
        {
          return ENODATA;
        }

      uint64_t mean = sum[k] * 1000 / n[k] / CYCLES_PER_US;
      printf("PERF,mem,alloc_mean,%" PRIu64 ".%03u,us,bytes=%u;n=%" PRIu32
             "\n", mean / 1000, (unsigned)(mean % 1000), 16u << k, n[k]);
      printf("PERF,mem,alloc_max,%" PRIu32 ",us,bytes=%u\n",
             peak[k] / CYCLES_PER_US, 16u << k);
    }

  return ret;
}

int main(int argc, char *argv[])
{
  const char *name = argc > 1 ? argv[1] : "all";
  bool all = !strcmp(name, "all");
  bool mem = !strcmp(name, "mem");
  bool sched = !strcmp(name, "sched");
  bool bw = !strcmp(name, "copy");
  bool startup = !strcmp(name, "boot");
  unsigned seconds = 1800;
  if ((!all && !mem && !sched && !bw && !startup) || argc > 3 ||
      (argc == 3 && !(all || mem)))
    {
      goto usage;
    }

  if (argc == 3)
    {
      char *end;
      long value = strtol(argv[2], &end, 10);
      if (*end || value < 1 || value > 3600)
        {
          goto usage;
        }

      seconds = value;
    }

  int ret = check_clock();
  if (!ret && (all || startup))
    {
      ret = boot();
    }

  if (!ret && (all || sched))
    {
      ret = schedule();
    }

  if (!ret && (all || bw))
    {
      ret = copy();
    }

  if (!ret && (all || mem))
    {
      ret = memory(seconds);
    }

  printf("PERF,%s,result,%d,errno,finished\n", name, ret);
  return ret ? EXIT_FAILURE : EXIT_SUCCESS;

usage:
  fprintf(stderr, "usage: perfbench {all [seconds]|boot|sched|mem [seconds]|copy}\n");
  return EXIT_FAILURE;
}
