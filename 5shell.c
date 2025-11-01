/* 5shell.c */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <sys/types.h>
#include <string.h>
#include <signal.h>
#include <errno.h>

struct execute_flags {
	char bg;			/* 0 == add to arr, -1 == wait, 1 == background */
	int *wait_arr;
	char fd_in;			/* 0 == free, 1 == O_RDONLY, -1 == done */
	char *fd_in_word;
	char fd_out;		/* 0 == free, 1 == O_TRUNC, 2 == O_APPEND, -1 == done */
	char *fd_out_word;
	char *fd_append_word;
	char pip;			/* 1 == connect pipe to stdin, 2 == to stdout, 3 == to both */
};

struct word_item {
	char count;
	char *word;
	struct word_item *next;
};

static void chldhdl(int n)
{
	int save_errno = errno;
	signal(SIGCHLD, chldhdl);
	while(wait4(-1, NULL, WNOHANG, NULL) > 0);
	errno = save_errno;
}

void clear_exec_f(struct execute_flags *exec_f)
{
	exec_f->bg = 0;
	if(exec_f->wait_arr) {
		free(exec_f->wait_arr);
		exec_f->wait_arr = NULL;
	}
	exec_f->fd_in = 0;
	if(exec_f->fd_in_word) {
		free(exec_f->fd_in_word);
		exec_f->fd_in_word = NULL;
	}
	exec_f->fd_out = 0;
	if(exec_f->fd_out_word) {
		free(exec_f->fd_out_word);
		exec_f->fd_out_word = NULL;
	}
	if(exec_f->fd_append_word) {
		free(exec_f->fd_append_word);
		exec_f->fd_append_word = NULL;
	}
	exec_f->pip = 0;
}

void add_pid_to_arr(int **arr, int n)
{
	int *tmp, i;
	if(!*arr) {
		*arr = malloc(sizeof(int) * 2);
		(*arr)[0] = n;
		(*arr)[1] = 0;
	} else {
		for(i = 0; (*arr)[i]; i++);
		tmp = malloc(sizeof(int) * (i + 2));
		for(i = 0; (*arr)[i]; i++) tmp[i] = (*arr)[i];
		tmp[i] = n;
		tmp[i + 1] = 0;
		free(*arr);
		*arr = tmp;
	}
}

void del_pid_from_arr(int **arr, int n)
{
	if(!*arr || n == 0) return;
	int *tmp, i;
	for(i = 0; (*arr)[i] && (*arr)[i] != n; i++);
	if((*arr)[i] == 0) return;
	(*arr)[i] = 0;
	for(i = 0; (*arr)[i]; i++);
	for(i++; (*arr)[i]; i++);
	if(i == 1) {
		free(*arr);
		*arr = NULL;
	} else {
		tmp = malloc(sizeof(int) * i);
		for(i = 0; (*arr)[i]; i++) tmp[i] = (*arr)[i];
		for(i++; (*arr)[i]; i++) tmp[i - 1] = (*arr)[i];
		tmp[i - 1] = 0;
		free(*arr);
		*arr = tmp;
	}
}

int find_exec_f_errors(struct execute_flags *exec_f)
{
	if(exec_f->fd_in > 0 && !exec_f->fd_in_word) {
		printf("Got no stdin name\n");
		return -1;
	}
	if(exec_f->fd_out > 0 && !exec_f->fd_out_word && !exec_f->fd_append_word) {
		printf("Got no stdout name\n");
		return -1;
	}
	if(exec_f->fd_in > 0 && (exec_f->pip == 1 || exec_f->pip == 3)) {
		printf("Got 2 of stdin\n");
		return -1;
	}
	if(exec_f->fd_out > 0 && exec_f->pip == 2) {
		printf("Got 2 of stdout\n");
		return -1;
	}
	return 0;
}



int save_word(char *buf, int *bufl, struct word_item **first, 
		struct word_item **last, struct execute_flags *exec_f)
{
	char *word = calloc((*bufl) + 1, sizeof(char));
	buf[*bufl] = 0;
	strcpy(word, buf);
	if(exec_f->fd_in > 0) exec_f->fd_in_word = word;
	else if(exec_f->fd_out > 0) {
		if(exec_f->fd_out == 1) exec_f->fd_out_word = word;
		else exec_f->fd_append_word = word;
	} else {
		if(!(*first)) {
			*first = *last = malloc(sizeof(struct word_item));
			(*last)->count = 1;
		} else {
			(*last)->next = malloc(sizeof(struct word_item));
			(*last)->next->count = (*last)->count + 1;
			*last = (*last)->next;
		}
		(*last)->next = NULL;
		(*last)->word = word;
	}
	*bufl = 0;
	return 0;
}
	
void del_word(struct word_item **first)
{
	struct word_item *tmp = *first;
	free(tmp->word);
	*first = tmp->next;
	free(tmp);
}

int add_char(char *buf, int *bufl, int c)
{
	(*bufl)++;
	if(*bufl >= 1024) {
		printf("Too long arg received\n");
		return -1;
	}
	buf[*bufl - 1] = c;
	return 0;
}

char **make_argv(const struct word_item *first)
{
	char **argv = NULL, **newargv = NULL;
	int argvi = 0, i;
	while(first) {
		newargv = calloc(sizeof(char *), argvi + 2);
		if(argv) for(i = 0; i < argvi; i++) newargv[i] = argv[i];
		newargv[argvi] = first->word;
		free(argv);
		argv = newargv;
		argvi++;
		first = first->next;
	}
	return argv;
}

void cd_argv(char **argv)
{
	if(argv[2]) {
		printf("cd must get exactly 1 argument\n");
		return;
	}
	if(!argv[1]) {
		char *env = getenv("HOME");
		if(!env) {
			printf("Cannot access home path\n");
			return;;
		}
		if(chdir(env) == -1) perror(env);
		return;
	}
	if(chdir(argv[1]) == -1) perror(argv[1]);
}

void execute_argv(char **argv, struct execute_flags *exec_f, int fd[2])
{
	if(argv[0][0] == 'c' && argv[0][1] == 'd' && argv[0][2] == 0) {
		cd_argv(argv);
		goto finish;
	}
	if(find_exec_f_errors(exec_f) == -1) goto finish;
	if(exec_f->bg <= 0) signal(SIGCHLD, SIG_DFL);
	int pid, fdtmp[2] = { -1, -1 };
	if(exec_f->pip >= 2) pipe(fdtmp);
	if((pid = fork()) == -1) {
		perror("fork");
		goto finish;
	}
	if(pid == 0) {
		int fdi, fdo;
		if(exec_f->fd_in > 0) {
			fdi = open(exec_f->fd_in_word, O_RDONLY);
			if(fdi == -1) {
				perror(exec_f->fd_in_word);
				exit(1);
			}
			dup2(fdi, 0);
			close(fdi);
		}
		if(exec_f->fd_out > 0) {
			if(exec_f->fd_out_word) 
				fdo = open(exec_f->fd_out_word, O_WRONLY|O_CREAT|O_TRUNC, 0666);
			else fdo = open(exec_f->fd_append_word, O_WRONLY|O_CREAT|O_APPEND, 0666);
			if(fdo == -1) {
				if(exec_f->fd_out_word) perror(exec_f->fd_out_word);
				else perror(exec_f->fd_append_word);
				exit(1);
			}
			dup2(fdo, 1);
			close(fdo);
		}
		if(exec_f->pip == 1 || exec_f->pip == 3) {
			if(fd[0] == -1) {
				printf("Got pipe with no out fd\n");
				exit(1);
			}
			dup2(fd[0], 0);
			close(fd[0]);
		}
		if(exec_f->pip >= 2) {
			dup2(fdtmp[1], 1);
			close(fdtmp[1]);
			close(fdtmp[0]);
		}
		execvp(argv[0], argv);
		perror(argv[0]);
		exit(1);
	}
	close(fdtmp[1]);
	close(fd[0]);
	fd[0] = fdtmp[0];
	fd[1] = -1;
	if(exec_f->fd_in > 0) exec_f->fd_in = -1;
	if(exec_f->fd_out > 0) exec_f->fd_out = -1;
	if(exec_f->pip > 1) exec_f->pip = 1;
	else exec_f->pip = 0;
	if(exec_f->bg <= 0) {
		add_pid_to_arr(&(exec_f->wait_arr), pid);
		if(exec_f->bg == -1) {
			int wr;
			while(exec_f->wait_arr) {
				wr = wait(NULL);
				del_pid_from_arr(&(exec_f->wait_arr), wr);
			}
			signal(SIGCHLD, chldhdl);
		}
	} else {
		if(exec_f->wait_arr) free(exec_f->wait_arr);
		exec_f->wait_arr = NULL;
	}
finish:
	free(argv);
	return;
}

int scan_divider(int c, int c2, struct execute_flags *exec_f)
{
	int c3;
	do { 
		c3 = c2;
		c2 = c;
	} while((c = getchar()) == c2);
	if(c2 == '&' && c != '\n') {
		printf("Got '&' not in the end\n");
		return -1;
	} else if(c3 != '&' && c2 == '&') {
		exec_f->bg = 1;
	} else if(c3 != '<' && c2 == '<' && exec_f->fd_in == 0) {
		exec_f->fd_in = 1;
	} else if(c2 == '>' && exec_f->fd_out == 0) {
		if(c3 == '>') exec_f->fd_out = 2;
		else exec_f->fd_out = 1;
	} else if(c2 == '|' && c3 != '|') {
		exec_f->pip += 2;
	} else {
		printf("Feature is not implemented yet\n");
		ungetc(c, stdin);
		return -1;
	}
	ungetc(c, stdin);
	return 0;
}

int main()
{
	signal(SIGCHLD, chldhdl);
	struct execute_flags exec_f = { 0, NULL, 0, NULL, 0, NULL, NULL, 0 };
	struct word_item *first = NULL, *last = NULL;
	char buf[1025];
	int c, c2 = 0, quotes = 0, bufl = 0, fd[2] = { -1, -1 };
	printf("> ");
	while((c = getchar()) != EOF) {
		switch(c) {
		case '&': case '>':	case '<': case '|':
		case ';': case '(': case ')':
			if(quotes) {
				if(add_char(buf, &bufl, c) == -1) goto clearstdin;
			} else { 
				if(c2 != ' ' && c2 != '\n' && c2 != 9 && c2 != 0) 
					if(-1 == save_word(buf, &bufl, &first, &last, &exec_f)) 
						goto clearstdin;
				if(scan_divider(c, c2, &exec_f) == -1) goto clearstdin;
				if(c == '|' && first) {
					execute_argv(make_argv(first), &exec_f, fd);
					goto nextcommand;
				} else if(c == '|') {
					printf("Got '|' as first word\n");
					goto clearstdin;
				}
			}
			break;
		case '\n':
			if(quotes) {
				printf("Odd count of qoutes received\n");
				goto newline;
			}
			if(c2 != ' ' && c2 != '\n' && c2 != 9 && c2 != 0 && c2 != '&' &&
					c2 != '>' && c2 != '<' && c2 != '|' && c2 != ';' &&
					c2 != '(' && c2 != ')') 
				if(-1 == save_word(buf, &bufl, &first, &last, &exec_f)) goto clearstdin;
			if(first && exec_f.pip < 2) {
				if(exec_f.bg == 0) exec_f.bg = -1;
				execute_argv(make_argv(first), &exec_f, fd);
			}
			goto newline;
		case '\"':
			if(c2 == '\\') {
				if(add_char(buf, &bufl, c) == -1) goto clearstdin;
			} else {
				if(quotes) quotes = 0;
				else quotes = 1;
			}
			break;
		case ' ':
		case 9:
			if(quotes) {
				if(add_char(buf, &bufl, c) == -1) goto clearstdin;
			} else {
				if(c2 == 9 || c2 == '\n' || c2 == 0 || c2 == ' ' || c2 == '&' ||
						c2 == '>' || c2 == '<' || c2 == '|' || c2 == ';' ||
						c2 == '(' || c2 == ')') break;
				if(-1 == save_word(buf, &bufl, &first, &last, &exec_f)) goto clearstdin;
			}
			break;
		case '\\':
			if(c2 != '\\') break;
		default:
			if(add_char(buf, &bufl, c) == -1) goto clearstdin;
		}
		c2 = c;
		continue;
clearstdin:
		if(c != '\n') while((c = getchar()) != '\n');
newline:
		close(fd[0]);
		close(fd[1]);
		fd[0] = fd[1] = -1;
		clear_exec_f(&exec_f);
		printf("> ");
nextcommand:
		while(first) del_word(&first);
		first = last = NULL;
		c2 = c = 0;
	}
	putchar('\n');
	return 0;
}
