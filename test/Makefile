# Host tests (gcc): make -C test run
T = mock touchtest tstest mousetest
all: $(T)
%: %.c
	gcc -Wall -ansi -pedantic -o $@ $< $(wildcard ../core/*.c)
run: all
	for t in $(T); do ./$$t | tail -1; done
