/****************************************************************************
 *
 * Copyright 2026 Samsung Electronics All Rights Reserved.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 ****************************************************************************/

#include <errno.h>
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>
#include <sys/socket.h>

#include "bridge_io.h"

int bridge_write_all(int fd, const uint8_t *data, size_t length)
{
	ssize_t written;

	while (length > 0) {
		written = write(fd, data, length);
		if (written < 0) {
			if (errno == EINTR) {
				continue;
			}
			return -1;
		}
		if (written == 0) {
			return -1;
		}
		data += written;
		length -= written;
	}

	return 0;
}

int bridge_send_all(int fd, const uint8_t *data, size_t length)
{
	ssize_t written;

	while (length > 0) {
		written = send(fd, data, length, 0);
		if (written < 0) {
			if (errno == EINTR) {
				continue;
			}
			return -1;
		}
		if (written == 0) {
			return -1;
		}
		data += written;
		length -= written;
	}

	return 0;
}

static int __baud_to_speed(int baud, speed_t *speed)
{
	switch (baud) {
	case 9600:
		*speed = B9600;
		break;
	case 19200:
		*speed = B19200;
		break;
	case 38400:
		*speed = B38400;
		break;
	case 57600:
		*speed = B57600;
		break;
	case 230400:
		*speed = B230400;
		break;
	case 576000:
		*speed = B576000;
		break;
	case 1000000:
		*speed = B1000000;
		break;
	case 1500000:
		*speed = B1500000;
		break;
	case 115200:
		*speed = B115200;
		break;
	default:
		errno = EINVAL;
		return -1;
	}
	return 0;
}

int bridge_set_uart_baud(int fd, int baud)
{
	struct termios tty;
	speed_t speed;

	if (__baud_to_speed(baud, &speed) < 0 || tcgetattr(fd, &tty) < 0) {
		return -1;
	}
	cfsetispeed(&tty, speed);
	cfsetospeed(&tty, speed);
	return tcsetattr(fd, TCSANOW, &tty);
}

int bridge_uart_baud_is_supported(int baud)
{
	speed_t speed;

	return __baud_to_speed(baud, &speed) == 0;
}

int bridge_open_uart(const char *path, int baud)
{
	struct termios tty;
	int fd = open(path, O_RDWR | O_NOCTTY);

	if (fd < 0) {
		return -1;
	}
	if (tcgetattr(fd, &tty) < 0) {
		close(fd);
		return -1;
	}

	tty.c_cflag &= ~(CSIZE | PARENB | CSTOPB);
#ifdef CRTSCTS
	tty.c_cflag &= ~CRTSCTS;
#endif
	tty.c_cflag |= CS8 | CLOCAL | CREAD;
	tty.c_iflag &= ~(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON | IXOFF | IXANY);
	tty.c_lflag &= ~(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
	tty.c_oflag &= ~OPOST;
	tty.c_cc[VMIN] = 0;
	tty.c_cc[VTIME] = 0;
	tcflush(fd, TCIOFLUSH);
	if (tcsetattr(fd, TCSANOW, &tty) < 0 || bridge_set_uart_baud(fd, baud) < 0) {
		close(fd);
		return -1;
	}

	return fd;
}
