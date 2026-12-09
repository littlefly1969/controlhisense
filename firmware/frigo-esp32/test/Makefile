test: test_thermostat
	./test_thermostat

test_thermostat: test_thermostat.c ../main/thermostat.c ../main/thermostat.h
	$(CC) -std=c11 -Wall -Wextra -Werror -O1 -o $@ test_thermostat.c ../main/thermostat.c -lm

clean:
	rm -f test_thermostat
