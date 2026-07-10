#include "pool.h"

#include <pthread.h>
#include <stdlib.h>

struct node {
	void *job;
	struct node *next;
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ready = PTHREAD_COND_INITIALIZER;
static struct node *head, *tail;
static void (*handle)(void *);

static void *worker(void *arg)
{
	(void)arg;
	for (;;) {
		struct node *n;

		pthread_mutex_lock(&lock);
		while (!head)
			pthread_cond_wait(&ready, &lock);
		n = head;
		head = n->next;
		if (!head)
			tail = NULL;
		pthread_mutex_unlock(&lock);

		handle(n->job);
		free(n);
	}
	return NULL;
}

void pool_start(int workers, void (*handler)(void *))
{
	pthread_t t;

	handle = handler;
	for (int i = 0; i < workers; i++) {
		pthread_create(&t, NULL, worker, NULL);
		pthread_detach(t);
	}
}

void pool_submit(void *job)
{
	struct node *n = malloc(sizeof(*n));

	n->job = job;
	n->next = NULL;
	pthread_mutex_lock(&lock);
	if (tail)
		tail->next = n;
	else
		head = n;
	tail = n;
	pthread_cond_signal(&ready);
	pthread_mutex_unlock(&lock);
}
