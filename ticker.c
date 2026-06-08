#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>

int main(int argc, char *argv[]) {
     // Check command-line arguments  
    if (argc != 2) {
        fprintf(stderr, "Usage: %s <udp_port>\n", argv[0]);
        exit(EXIT_FAILURE);
    }

    int udp_port = atoi(argv[1]);

     // Create UDP socket  
    int sockfd = socket(AF_INET, SOCK_DGRAM, 0);
    if (sockfd < 0) {
        perror("Socket creation failed");
        exit(EXIT_FAILURE);
    }

     // Allow multiple sockets (multiple tickers) to use the same port  
    int opt_reuse = 1;
    setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, &opt_reuse, sizeof(opt_reuse));

    struct sockaddr_in serv_addr;
    memset(&serv_addr, 0, sizeof(serv_addr));
    serv_addr.sin_family = AF_INET;
    serv_addr.sin_addr.s_addr = INADDR_ANY;
    serv_addr.sin_port = htons(udp_port);

    if (bind(sockfd, (struct sockaddr *)&serv_addr, sizeof(serv_addr)) < 0) {
        perror("Bind failed");
        exit(EXIT_FAILURE);
    }

    printf("[TICKER] LISTENING udp_port=%d\n", udp_port);

    char buffer[2048];
     // Main loop: wait for UDP broadcast messages  
    while (1) {
        memset(buffer, 0, sizeof(buffer));
        int bytes_read = recvfrom(sockfd, buffer, sizeof(buffer) - 1, 0, NULL, NULL);
        if (bytes_read > 0) {
             // Remove trailing newline for clean output format  
            buffer[strcspn(buffer, "\n")] = 0;
            printf("[TICKER] RECEIVED %s\n", buffer);
        }
    }

    close(sockfd);
    return 0;
}