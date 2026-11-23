/****************************************************************************
 *
 * Copyright 2019 Samsung Electronics All Rights Reserved.
 * Author: Nitish Ambastha <nitish.a@samsung.com>
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing,
 * software distributed under the License is distributed on an
 * "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
 * either express or implied. See the License for the specific
 * language governing permissions and limitations under the License.
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/
#include <tinyara/config.h>
#include <tinyara/pm/pm.h>

#include <sys/types.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <fcntl.h>
#include <errno.h>
#include <unistd.h>
#include <pthread.h>
#include <signal.h>
#include <time.h>
#include <sys/stat.h>

#include <tinyara/fs/ioctl.h>

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

#define PM_DRVPATH "/dev/pm"

/* The NuttX 12.13.0 kernel carves the TLS area and the copied argv strings
 * out of the task stack, so the 1 KiB stack the old kernel accepted leaves
 * too little room for printf, open, ioctl and pthread_create.
 */

#define PM_TEST_STACKSIZE 2048

/* Signal that the wake-up timer test receives on each expiration */

#define PM_WAKEUP_TIMER_SIGNO SIGUSR1

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static int is_running;


static int pm_sleep_test(void *args)
{
	printf("pm sleep thread start (time: %d)\n", (int)args);

	int fd = open(PM_DRVPATH, O_WRONLY);
	if (fd < 0) {
		printf("Fail to open pm sleep(errno %d)", get_errno());
		return -1;
	}

	while (is_running) {
		if (ioctl(fd, PMIOC_SLEEP, (int)args) < 0) {
			printf("Fail to pm sleep(errno %d)\n", get_errno());
			close(fd);
			return -1;
		}
	}
	close(fd);
	return 0;
}

/* Run a periodic POSIX timer that is a PM wake-up source.  The timer is
 * created through PMIOC_TIMER_CREATE, so the board sleeps between the
 * expirations and is woken by the hardware timer for each one, without
 * pm_sleep().
 */

static int pm_wakeup_timer_test(void *args)
{
	int interval_ms = (int)args;
	pm_timer_arg_t timer_arg;
	struct itimerspec its;
	struct sigevent ev;
	struct timespec prev;
	struct timespec now;
	timer_t timerid;
	sigset_t set;
	long elapsed_ms;
	int count = 0;
	int ret;
	int fd;

	printf("pm wakeup timer thread start (interval: %d ms)\n", interval_ms);

	/* Take the timer signal with sigwaitinfo() only */

	sigemptyset(&set);
	sigaddset(&set, PM_WAKEUP_TIMER_SIGNO);
	ret = pthread_sigmask(SIG_BLOCK, &set, NULL);
	if (ret != 0) {
		printf("Fail to block the wakeup timer signal(%d)\n", ret);
		return -1;
	}

	fd = open(PM_DRVPATH, O_WRONLY);
	if (fd < 0) {
		printf("Fail to open pm(errno %d)\n", get_errno());
		return -1;
	}

	/* Signal this thread, not the task group */

	memset(&ev, 0, sizeof(ev));
	ev.sigev_notify = SIGEV_SIGNAL | SIGEV_THREAD_ID;
	ev.sigev_signo = PM_WAKEUP_TIMER_SIGNO;
	ev.sigev_notify_thread_id = gettid();

	timer_arg.clockid = CLOCK_MONOTONIC;
	timer_arg.evp = &ev;
	timer_arg.timerid = &timerid;

	if (ioctl(fd, PMIOC_TIMER_CREATE, (unsigned long)&timer_arg) < 0) {
		printf("Fail to create wakeup timer(errno %d)\n", get_errno());
		close(fd);
		return -1;
	}

	its.it_value.tv_sec = interval_ms / 1000;
	its.it_value.tv_nsec = (interval_ms % 1000) * 1000000;
	its.it_interval = its.it_value;

	clock_gettime(CLOCK_MONOTONIC, &prev);

	if (timer_settime(timerid, 0, &its, NULL) < 0) {
		printf("Fail to set wakeup timer(errno %d)\n", get_errno());
		ioctl(fd, PMIOC_TIMER_DELETE, (unsigned long)timerid);
		close(fd);
		return -1;
	}

	while (is_running) {
		ret = sigwaitinfo(&set, NULL);
		if (ret < 0) {
			if (get_errno() == EINTR) {
				continue;
			}

			printf("Fail to wait wakeup timer(errno %d)\n", get_errno());
			break;
		}

		clock_gettime(CLOCK_MONOTONIC, &now);
		elapsed_ms = (now.tv_sec - prev.tv_sec) * 1000 + (now.tv_nsec - prev.tv_nsec) / 1000000;
		prev = now;

		printf("pm wakeup timer expired (count: %d, elapsed: %ld ms)\n", ++count, elapsed_ms);
	}

	ioctl(fd, PMIOC_TIMER_DELETE, (unsigned long)timerid);
	close(fd);
	return 0;
}

static void _pm_suspend(char *name)
{
	pm_domain_arg_t domain_arg;
	int domain_id;
	int fd = open(PM_DRVPATH, O_WRONLY);
	if (fd < 0) {
		printf("Fail to open pm(errno %d)", get_errno());
		return;
	}
	domain_arg.domain_name = name;
	if (ioctl(fd, PMIOC_DOMAIN_REGISTER, &domain_arg) < 0) {
		printf("Fail to register pm domain(errno %d)", get_errno());
		close(fd);
		return;
	}
	domain_id = domain_arg.domain_id;

	if(ioctl(fd, PMIOC_SUSPEND, domain_id) < 0) {
		printf("Fail to suspend(errno %d)\n", get_errno());
	}
	close(fd);
}

static void _pm_resume(char *name)
{
	pm_domain_arg_t domain_arg;
	int domain_id;
	int fd = open(PM_DRVPATH, O_WRONLY);
	if (fd < 0) {
		printf("Fail to open pm(errno %d)", get_errno());
		return;
	}
	domain_arg.domain_name = name;
	if (ioctl(fd, PMIOC_DOMAIN_REGISTER, &domain_arg) < 0) {
		printf("Fail to register pm domain(errno %d)", get_errno());
		close(fd);
		return;
	}
	domain_id = domain_arg.domain_id;

	if(ioctl(fd, PMIOC_RESUME, domain_id) < 0) {
		printf("Fail to resume(errno %d)\n", get_errno());
	}
	close(fd);
}

static int pm_suspend_resume_test(void)
{
	printf("pm supend resume repeat test start\n");
	pm_domain_arg_t domain_arg;
	int domain_id;
	int test_count = 0;
	int fd = open(PM_DRVPATH, O_WRONLY);
	if (fd < 0) {
		printf("Fail to open pm(errno %d)", get_errno());
		return -1;
	}

	domain_arg.domain_name = "SUSPEND_TEST";
	if (ioctl(fd, PMIOC_DOMAIN_REGISTER, &domain_arg) < 0) {
		printf("Fail to register pm domain(errno %d)", get_errno());
		close(fd);
		return -1;
	}
	domain_id = domain_arg.domain_id;

	int count = 0;
	while (is_running) {
		if (count == 0) {
			test_count++;
			printf("call suspend(%d)\n", test_count);
			_pm_suspend("SUSPEND_TEST");
		} else if (count == 2) {
			printf("call resume(%d)\n", test_count);
			_pm_resume("SUSPEND_TEST");
		}
		count = (count + 1) % 20;
		sleep(1);
	}

	close(fd);
	return 0;
}

static int start_pm_test(int argc, char *argv[])
{
	pthread_t suspend_resume_tid = 0;
	pthread_t pm_sleep_tid = 0;
	pthread_t wakeup_timer_tid = 0;
	int ret;
	int fd;
	bool suspend_resume_test = false;
	bool timed_wakeup_test = false;
	bool wakeup_timer_test = false;
	int timed_wakeup_time = 100;  // 100 ms
	int wakeup_timer_time = 1000;  // 1000 ms

	printf("######################### PM LONG TERM TEST START #########################\n");

	fd = open(PM_DRVPATH, O_WRONLY);
	if (fd < 0) {
		printf("Fail to open pm start(errno %d)", get_errno());
		return -1;
	}

	if(ioctl(fd, PMIOC_START, 0) < 0) {
		printf("Fail to pm start(errno %d)\n", get_errno());
		close(fd);
		return -1;
	}

	for (int i = 1; i < argc; i++) {
		if (strncmp(argv[i], "--lock-test", 12) == 0 || strncmp(argv[i], "-l", 3) == 0) {
			suspend_resume_test = true;

		} else if (strncmp(argv[i], "--timed-wakeup", 15) == 0 || strncmp(argv[i], "-t", 3) == 0) {
			timed_wakeup_test = true;
			if (i + 1 < argc && argv[i + 1][0] != '-') {
				timed_wakeup_time = atoi(argv[++i]);
			}
		} else if (strncmp(argv[i], "--wakeup-timer", 15) == 0 || strncmp(argv[i], "-w", 3) == 0) {
			wakeup_timer_test = true;
			if (i + 1 < argc && argv[i + 1][0] != '-') {
				wakeup_timer_time = atoi(argv[++i]);
			}
		}
	}

	if (wakeup_timer_test && wakeup_timer_time <= 0) {
		printf("Invalid wakeup timer interval(%d ms)\n", wakeup_timer_time);
		close(fd);
		return -1;
	}

	if (suspend_resume_test) {
		if (pthread_create(&suspend_resume_tid, NULL, (pthread_startroutine_t)pm_suspend_resume_test, NULL) < 0) {
			printf("Failed to create suspend test pthread(%d):\n", get_errno());
			close(fd);
			return -1;
		}
	}

	if (timed_wakeup_test) {
		if (pthread_create(&pm_sleep_tid, NULL, (pthread_startroutine_t)pm_sleep_test, (void*)timed_wakeup_time) < 0) {
			printf("Failed to create pm sleep pthread(%d):\n", get_errno());
			if (suspend_resume_test) {
				pthread_cancel(suspend_resume_tid);
			}
			close(fd);
			return -1;
		}
		pthread_setname_np(pm_sleep_tid, "pm_sleep_test");
	}

	if (wakeup_timer_test) {
		ret = pthread_create(&wakeup_timer_tid, NULL, (pthread_startroutine_t)pm_wakeup_timer_test, (void *)wakeup_timer_time);
		if (ret != 0) {
			printf("Failed to create pm wakeup timer pthread(%d):\n", ret);
			wakeup_timer_tid = 0;
		} else {
			pthread_setname_np(wakeup_timer_tid, "pm_wakeup_timer");
		}
	}

	if (suspend_resume_test) {
		ret = pthread_join(suspend_resume_tid, NULL);
		if (ret != 0) {
			printf("Fail to join suspend_resume_tid thread(%d):\n", ret);
		}
	}

	if (timed_wakeup_test) {
		ret = pthread_join(pm_sleep_tid, NULL);
		if (ret != 0) {
			printf("Fail to join pm_sleep_tid thread(%d):\n", ret);
		}
	}

	if (wakeup_timer_tid != 0) {
		ret = pthread_join(wakeup_timer_tid, NULL);
		if (ret != 0) {
			printf("Fail to join wakeup_timer_tid thread(%d):\n", ret);
		}
	}

	close(fd);
	printf("######################### PM LONG TERM TEST END #########################\n");

	return 0;
}

static void help_func(void)
{
	printf("usage: power <command> \n\n");
	printf("The example power is intended for testing power management.\n");
	printf("\n");
	printf("These are power management test commands:\n");
	printf("\n");
	printf("The basic test involves transitioning the chipset into a power-saving mode (sleep) and subsequently waking it up.\n");
	printf("and it is testing suspending of power managemenet operation and resuming for block ender chipset sleep mode.\n");
	printf("   start [options]\t\t Start power management test\n");
	printf("   stop           \t\t stop power management test\n");
	printf("   options: -l, --lock-test              \t\t Test pm suspend/resume API\n");
	printf("            -t, --timed-wakeup [time(ms)]\t\t Test timed wakeup (default 100ms)\n");
	printf("            -w, --wakeup-timer [time(ms)]\t\t Test periodic wakeup timer (default 1000ms)\n");
	printf("\n");
	printf("start and stop are used to control the power management test.\n");
	printf("   suspend <name>\t\t Suspend power management test\n");
	printf("   resume  <name>\t\t Start power management test\n");
	printf("\n");
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/
#ifdef CONFIG_BUILD_KERNEL
int main(int argc, FAR char *argv[])
#else
int power_main(int argc, char *argv[])
#endif
{
	int pid;

	if (argc < 2 || strncmp(argv[1], "help", 5) == 0) {
		help_func();
		return 0;
	}

	if (strncmp(argv[1], "start", 6) == 0) {
		if (is_running) {
			printf("power test is already running\n");
			return 0;
		}

		is_running = true;

		pid = task_create("start_pm_test", 100, PM_TEST_STACKSIZE, start_pm_test, argv + 1);
		if (pid < 0) {
			printf("Fail to create start_pm_test task(errno %d)\n", get_errno());
			is_running = false;
			return -1;
		}


	} else if (strncmp(argv[1], "stop", 5) == 0) {
		if (!is_running) {
			printf("power test is not running\n");
			return 0;
		}

		is_running = false;

	} else if (strncmp(argv[1], "suspend", 8) == 0 && argc == 3) {
		_pm_suspend(argv[2]);
		printf("Done pm suspend domain: %s\n", argv[2]);
	} else if (strncmp(argv[1], "resume", 7) == 0 && argc == 3) {
		_pm_resume(argv[2]);
		printf("Done pm resume domain: %s\n", argv[2]);
	} else {
		help_func();
	}

	return EXIT_SUCCESS;
}
