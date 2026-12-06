/*
 * SPDX-FileCopyrightText: 2026 Nguyen Hoàng Ky <nhktmdzhg@gmail.com>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 */

/**
 * @file notify.h
 * @brief Desktop notifications sent by the Lotus addon.
 */

#ifndef _SRC_NOTIFY_H_
#define _SRC_NOTIFY_H_

/**
 * @brief Tells the user that uinput modes cannot work without the Lotus uinput server.
 */
void notifyMissingUinputServer();

#endif // _SRC_NOTIFY_H_
