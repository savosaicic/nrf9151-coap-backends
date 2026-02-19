NAME    := coap-server
CC      := gcc
SRC     := coap_sensor_server.c
OBJ     := $(SRC:.c=.o)
CFLAGS  := -Wall -Wextra -Werror
LDFLAGS := -lcoap-3 -lsqlite3 -lcjson

all: $(NAME)

$(NAME): $(OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

debug: CFLAGS += -g
debug: $(NAME)

clean:
	rm -f $(OBJ)

fclean: clean
	rm -f $(NAME) sensors.db

re: fclean all

.PHONY: all clean fclean re
