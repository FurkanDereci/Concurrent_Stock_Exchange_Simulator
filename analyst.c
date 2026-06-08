#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/select.h>

int main(int argc, char *argv[]) {
     // Check command-line arguments  
    if (argc != 4) {
        fprintf(stderr, "Usage: %s <server_ip> <tcp_port> <username>\n", argv[0]);
        exit(EXIT_FAILURE);
    }

    char *server_ip = argv[1];
    int tcp_port = atoi(argv[2]);
    char *username = argv[3];

     // Setup TCP socket  
    int sockfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sockfd < 0) {
        perror("Socket creation failed");
        exit(EXIT_FAILURE);
    }

    struct sockaddr_in serv_addr;
    memset(&serv_addr, 0, sizeof(serv_addr));
    serv_addr.sin_family = AF_INET;
    serv_addr.sin_port = htons(tcp_port);
    
    if (inet_pton(AF_INET, server_ip, &serv_addr.sin_addr) <= 0) {
        perror("Invalid address/ Address not supported");
        exit(EXIT_FAILURE);
    }

    if (connect(sockfd, (struct sockaddr *)&serv_addr, sizeof(serv_addr)) < 0) {
        perror("Connection Failed");
        exit(EXIT_FAILURE);
    }

     // Print connection log  
    printf("[ANALYST %s] CONNECTED server=%s:%d\n", username, server_ip, tcp_port);

     // Automatically send JOIN ANALYST upon connection  
    char join_msg[128];
    snprintf(join_msg, sizeof(join_msg), "JOIN ANALYST %s\n", username);
    send(sockfd, join_msg, strlen(join_msg), 0);
    printf("[ANALYST %s] SENT JOIN\n", username);

    fd_set read_fds;
    int max_fd = sockfd > STDIN_FILENO ? sockfd : STDIN_FILENO;
    char buffer[512];

     // Main I/O multiplexing loop for the client  
    while (1) {
        FD_ZERO(&read_fds);
        FD_SET(STDIN_FILENO, &read_fds);
        FD_SET(sockfd, &read_fds);

        int activity = select(max_fd + 1, &read_fds, NULL, NULL, NULL);
        if (activity < 0) {
            perror("Select error");
            break;
        }

         // 1. Check if server sent data  
        if (FD_ISSET(sockfd, &read_fds)) {
            memset(buffer, 0, sizeof(buffer));
            int bytes_read = recv(sockfd, buffer, sizeof(buffer) - 1, 0);
            
            if (bytes_read <= 0) {
                 // Server disconnected or shutdown  
                printf("[ANALYST %s] DISCONNECTED reason=shutdown\n", username);
                break;
            }
            
             // Print received lines one by one  
            char *token = strtok(buffer, "\n");
            while (token != NULL) {
                if (strcmp(token, "SERVER_SHUTDOWN") == 0) {
                     // Server is closing, exit cleanly  
                    printf("[ANALYST %s] DISCONNECTED reason=shutdown\n", username);
                    close(sockfd);
                    return 0;
                }
                
                printf("[ANALYST %s] RECEIVED %s\n", username, token);
                
                 // If we received OK QUIT, it means our disconnect request was approved  
                if (strcmp(token, "OK QUIT") == 0) {
                    printf("[ANALYST %s] DISCONNECTED reason=QUIT\n", username);
                    close(sockfd);
                    return 0;
                }
                token = strtok(NULL, "\n");
            }
        }

         // 2. Check if user typed something in terminal (stdin)  
        if (FD_ISSET(STDIN_FILENO, &read_fds)) {
            memset(buffer, 0, sizeof(buffer));
            
             // fgets returns NULL when Ctrl+D is pressed  
            if (fgets(buffer, sizeof(buffer), stdin) == NULL) {
                char *quit_msg = "QUIT\n";
                send(sockfd, quit_msg, strlen(quit_msg), 0);
                printf("[ANALYST %s] SENT QUIT\n", username);
                 // Do not break loop here; wait for OK QUIT response from server  
            } else {
                 // Remove trailing newline from fgets to format print cleanly  
                char cmd_copy[512];
                strcpy(cmd_copy, buffer);
                cmd_copy[strcspn(cmd_copy, "\n")] = 0;
                
                if (strlen(cmd_copy) > 0) {
                    send(sockfd, buffer, strlen(buffer), 0);
                    printf("[ANALYST %s] SENT %s\n", username, cmd_copy);
                }
            }
        }
    }

    close(sockfd);
    return 0;
}