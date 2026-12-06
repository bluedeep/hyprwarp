#ifndef HYPRWARP_INSTANCE_LOCK_H
#define HYPRWARP_INSTANCE_LOCK_H

/*
 * Acquire a per-user runtime lock for the lifetime of the process.
 * Returns 0 on success, -1 if another instance is running or the lock
 * cannot be created.
 */
int instance_lock_acquire(void);

/* Release the lock. Safe to call when no lock was acquired. */
void instance_lock_release(void);

#endif
