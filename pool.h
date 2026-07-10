#ifndef POOL_H
#define POOL_H

void pool_start(int workers, void (*handler)(void *));
void pool_submit(void *job);

#endif
