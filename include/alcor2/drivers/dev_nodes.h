/**
 * @file include/alcor2/drivers/dev_nodes.h
 * @brief The files of /dev.
 */

#ifndef ALCOR2_DRIVERS_DEV_NODES_H
#define ALCOR2_DRIVERS_DEV_NODES_H

/** @brief Create null, zero, tty and fb. To call once /dev is mounted. */
void dev_nodes_init(void);

#endif
