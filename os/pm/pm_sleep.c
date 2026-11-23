/****************************************************************************
 *
 * Copyright 2024 Samsung Electronics All Rights Reserved.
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
/************************************************************************
 * pm/pm_sleep.c
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in
 *    the documentation and/or other materials provided with the
 *    distribution.
 * 3. Neither the name NuttX nor the names of its contributors may be
 *    used to endorse or promote products derived from this software
 *    without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS
 * FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE
 * COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT,
 * INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING,
 * BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS
 * OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED
 * AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN
 * ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 *
 ************************************************************************/

/************************************************************************
 * Included Files
 ************************************************************************/

#include <tinyara/config.h>
#include <tinyara/pm/pm.h>
#include <tinyara/irq.h>
#include <tinyara/wdog.h>
#include <tinyara/clock.h>
#include <tinyara/cancelpt.h>
#include <tinyara/semaphore.h>
#include <tinyara/tls.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <debug.h>

/************************************************************************
 * Private Types
 ************************************************************************/

/* The state of one pm_sleep() call, on the stack of the sleeping thread */

struct pm_sleep_s {
	struct pm_wdog_s pmwd;	/* Wake-up timer of the sleep */
	sem_t sem;		/* Posted when the wake-up timer expires */
};

/************************************************************************
 * Private Functions
 ************************************************************************/

/************************************************************************
 * Name: __pm_sleep_timeout
 *
 * Description:
 *   Expiry function of the pm_sleep() wake-up timer.  It wakes up the
 *   sleeping thread.
 *
 ************************************************************************/

static void __pm_sleep_timeout(wdparm_t arg)
{
	FAR struct pm_sleep_s *pmsleep = (FAR struct pm_sleep_s *)arg;

	(void)nxsem_post(&pmsleep->sem);
}

/************************************************************************
 * Name: __pm_sleep_cleanup
 *
 * Description:
 *   Cleanup handler that pm_sleep() pushes on the cleanup stack of the
 *   sleeping thread.  It stops the wake-up timer, which lives on the stack
 *   of the thread, when the thread is terminated while it sleeps: an
 *   asynchronous pthread_cancel() runs it in the context of the cancelling
 *   thread, and an exit from a signal handler runs it before the stack is
 *   released.
 *
 *   The semaphore is left alone.  On a cancel the thread may still be on
 *   its wait list, and nxtask_recover() takes it off.
 *
 ************************************************************************/

static void __pm_sleep_cleanup(FAR void *arg)
{
	FAR struct pm_sleep_s *pmsleep = (FAR struct pm_sleep_s *)arg;

	(void)pm_wd_cancel(&pmsleep->pmwd);
}

#ifdef CONFIG_CANCELLATION_POINTS
/************************************************************************
 * Name: __pm_sleep_enter_cancel
 *
 * Description:
 *   Let a deferred cancellation of the thread, and the exit of its task
 *   group, wake pm_sleep().  nxnotify_cancellation() wakes a thread that
 *   waits on a semaphore with ECANCELED only inside a cancellation point,
 *   so count the wait of pm_sleep() as one.
 *
 *   enter_cancellation_point() is not used: it and
 *   leave_cancellation_point() exit the thread when a cancellation is
 *   pending, but pm_sleep() runs inside ioctl(), which has to return to
 *   drop the reference it holds on the file.  pm_sleep() returns ECANCELED
 *   instead, and the thread exits at the next cancellation point of the
 *   caller.
 *
 * Input Parameters:
 *   tls     - TLS of the calling thread
 *   entered - Set to true if the wait counts as a cancellation point
 *
 * Returned Value:
 *   -ECANCELED if a cancellation is pending, OK otherwise.
 *
 * Assumptions:
 *   Called inside the critical section, which nxnotify_cancellation() also
 *   takes, so that no cancellation is missed before the wait starts.
 *
 ************************************************************************/

static int __pm_sleep_enter_cancel(FAR struct tls_info_s *tls, FAR bool *entered)
{
	/* Same condition as enter_cancellation_point(): cancellation enabled
	 * and deferred, or nested in an outer cancellation point.
	 */

	if (((tls->tl_cpstate & CANCEL_FLAG_NONCANCELABLE) == 0u &&
	     (tls->tl_cpstate & CANCEL_FLAG_CANCEL_ASYNC) == 0u) ||
	    tls->tl_cpcount > 0) {
		if ((tls->tl_cpstate & CANCEL_FLAG_CANCEL_PENDING) != 0u) {
			return -ECANCELED;
		}

		DEBUGASSERT(tls->tl_cpcount < INT16_MAX);
		tls->tl_cpcount++;
		*entered = true;
	}

	return OK;
}

/************************************************************************
 * Name: __pm_sleep_leave_cancel
 *
 * Description:
 *   End the cancellation point that __pm_sleep_enter_cancel() entered,
 *   without exiting the thread for a pending cancellation.
 *
 ************************************************************************/

static void __pm_sleep_leave_cancel(FAR struct tls_info_s *tls, bool entered)
{
	if (entered) {
		DEBUGASSERT(tls->tl_cpcount > 0);
		tls->tl_cpcount--;
	}
}
#else
#  define __pm_sleep_enter_cancel(tls, entered) (OK)
#  define __pm_sleep_leave_cancel(tls, entered)
#endif

/************************************************************************
 * Public Functions
 ************************************************************************/

/************************************************************************
 * Name: pm_sleep
 *
 * Description:
 *   This function allows the board to sleep for given time interval.
 *   When this function is called, it is expected that board will sleep for
 *   given duration of time. But for some cases board might not go
 *   to sleep instantly if :
 *      1. system is in pm lock (pm state transition is locked)
 *      2. Other threads(other than idle) are running
 *      3. NORMAL to SLEEP state threshold time is large
 *
 *   A deferred cancellation of the thread ends the sleep early with
 *   ECANCELED, and the thread exits at its next cancellation point.
 *
 * Parameters:
 *   milliseconds - expected board sleep duration
 *
 * Return Value:
 *   OK - success
 *   ERROR - error, with errno set (ECANCELED if the thread is cancelled)
 *
 ************************************************************************/

int pm_sleep(int milliseconds)
{
	FAR struct tls_info_s *tls;
	struct pm_sleep_s pmsleep;
	irqstate_t flags;
	sclock_t delay;
	bool cancelpt = false;
	int ret;

	if (milliseconds < 0) {
		set_errno(EINVAL);
		return ERROR;
	}

	if (milliseconds == 0) {
		return OK;
	}

	delay = MSEC2TICK(milliseconds);
	if (delay <= 0) {
		delay = 1;
	}

	memset(&pmsleep, 0, sizeof(pmsleep));
	nxsem_init(&pmsleep.sem, 0, 0);

	tls = tls_get_info();

	/* The critical section is held until the thread blocks, so that a
	 * cancellation either is seen pending here or wakes the wait.
	 */

	flags = enter_critical_section();

	ret = __pm_sleep_enter_cancel(tls, &cancelpt);
	if (ret < 0) {
		goto errout;
	}

	/* Stop the wake-up timer also if the thread is terminated while it
	 * sleeps, since the timer is on the stack of the thread.
	 */

	tls_cleanup_push(tls, __pm_sleep_cleanup, &pmsleep);

	/* Start the wake-up timer of the sleep.  The PM keeps it in its wake-up
	 * list, so pm_idle() programs the hardware timer that wakes the board
	 * when it expires.
	 */

	ret = pm_wd_start(&pmsleep.pmwd, delay, __pm_sleep_timeout, (wdparm_t)&pmsleep);
	if (ret < 0) {
		pmdbg("pm_sleep: pm_wd_start failed: %d\n", ret);
	} else {
		/* Wait until the timer expires or the thread is cancelled */

		do {
			ret = nxsem_wait(&pmsleep.sem);
		} while (ret == -EINTR);
	}

	/* Stop the timer if the wait ended for another reason.  The handler is
	 * popped without running it and the timer is stopped here, so that it
	 * is also stopped without the cleanup stack (CONFIG_TLS_NCLEANUP=0).
	 */

	tls_cleanup_pop(tls, 0);
	(void)pm_wd_cancel(&pmsleep.pmwd);

	__pm_sleep_leave_cancel(tls, cancelpt);

errout:
	leave_critical_section(flags);
	nxsem_destroy(&pmsleep.sem);

	if (ret < 0) {
		set_errno(-ret);
		return ERROR;
	}

	return OK;
}
