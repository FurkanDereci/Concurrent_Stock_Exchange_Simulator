#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <fcntl.h>
#include <ctype.h>
#include <time.h>
#include <signal.h>
#include <errno.h>

#define MAX_STOCKS 100   // Maximum number of stocks loaded from file  
#define MAX_CLIENTS 50   // Safe margin above the required 10 clients  
#define SYMBOL_LEN 9     // 8 chars for symbol + 1 for null terminator  

// Structure to hold global stock data  
typedef struct {
    char symbol[SYMBOL_LEN];
    double price;        // Stored with 2 decimal places  
} stock_t;

// Structure for individual portfolio items (TRADER only)  
typedef struct {
    char symbol[SYMBOL_LEN];
    int qty;
} portfolio_item_t;

// Minimum required structure by the assignment document with added fields  
typedef struct {
    int fd;
    char username[32];
    char type[16];       // TRADER or ANALYST  
    char line_buf[512];  // partial read buffer  
    int buf_len;         // current length of data in line_buf  
    
    // portfolio: design is left to you (TRADER only)  
    portfolio_item_t portfolio[MAX_STOCKS];
    int portfolio_count; // number of different stocks owned  
} client_t;

// Global or static arrays to manage state  
stock_t global_stocks[MAX_STOCKS];
int total_stock_count = 0;

client_t clients[MAX_CLIENTS];

// Global flag for graceful shutdown via SIGINT  
volatile sig_atomic_t shutdown_flag = 0;

// Signal handler for Ctrl+C  
void handle_sigint(int sig) {
    (void)sig; // Unused parameter  
    shutdown_flag = 1;
}

// Helper function to broadcast all stock prices via UDP  
void broadcast_prices(int udp_fd, int udp_port) {
    char buffer[2048] = "PRICE_UPDATE";
    
    for (int i = 0; i < total_stock_count; i++) {
        char stock_info[64];
        // Format: symbol:price  
        snprintf(stock_info, sizeof(stock_info), " %s:%.2f", global_stocks[i].symbol, global_stocks[i].price);
        
        // Ensure we don't overflow the buffer  
        if (strlen(buffer) + strlen(stock_info) < sizeof(buffer) - 2) {
            strcat(buffer, stock_info);
        }
    }
    strcat(buffer, "\n");
    // Send the broadcast message  
    struct sockaddr_in broadcast_addr;
    memset(&broadcast_addr, 0, sizeof(broadcast_addr));
    broadcast_addr.sin_family = AF_INET;
    broadcast_addr.sin_addr.s_addr = inet_addr("255.255.255.255");
    broadcast_addr.sin_port = htons(udp_port);

    sendto(udp_fd, buffer, strlen(buffer), 0, (struct sockaddr *)&broadcast_addr, sizeof(broadcast_addr));
}

// Helper function to process complete commands from clients  
void handle_client_command(int client_idx, char *command, FILE *log_fp, int udp_fd, int udp_port) {
    char cmd[32] = {0};
    char arg1[32] = {0};
    char arg2[32] = {0};
    char response[512] = {0};
    
    // Parse the basic command structure  
    int parsed = sscanf(command, "%31s %31s %31s", cmd, arg1, arg2);
    if (parsed <= 0) return;

    client_t *c = &clients[client_idx];

    // 1. Handle JOIN command  
    if (strcmp(cmd, "JOIN") == 0) {
        if (parsed < 3) {
            snprintf(response, sizeof(response), "ERR UNKNOWN_COMMAND\n");
            send(c->fd, response, strlen(response), 0);
            return;
        }
        
        // Check for duplicate username  
        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (clients[i].fd > 0 && i != client_idx && strcmp(clients[i].username, arg2) == 0) {
                snprintf(response, sizeof(response), "ERR JOIN name_taken\n");
                send(c->fd, response, strlen(response), 0);
                return;
            }
        }

        // Register the client  
        strncpy(c->type, arg1, sizeof(c->type) - 1);
        strncpy(c->username, arg2, sizeof(c->username) - 1);
        
        snprintf(response, sizeof(response), "OK JOIN %s\n", c->username);
        send(c->fd, response, strlen(response), 0);

        // Log the JOIN event  
        printf("[SERVER] JOIN username=%s type=%s fd=%d\n", c->username, c->type, c->fd);
        if (log_fp) {
            fprintf(log_fp, "[SERVER] JOIN username=%s type=%s fd=%d\n", c->username, c->type, c->fd);
            fflush(log_fp);
        }
        return;
    }

    // 2. Check if client is registered before allowing other commands  
    if (strlen(c->username) == 0) {
        snprintf(response, sizeof(response), "ERR NOT_JOINED\n");
        send(c->fd, response, strlen(response), 0);
        return;
    }

    // 3. Handle commands based on client type  
    if (strcmp(cmd, "QUIT") == 0) {
        snprintf(response, sizeof(response), "OK QUIT\n");
        send(c->fd, response, strlen(response), 0);
        
        // Disconnect logic will be handled by the main loop when recv() returns 0  
    }
    else if (strcmp(cmd, "BUY") == 0 || strcmp(cmd, "SELL") == 0) {
        if (strcmp(c->type, "ANALYST") == 0) {
            snprintf(response, sizeof(response), "ERR UNAUTHORIZED\n");
            send(c->fd, response, strlen(response), 0);
            return;
        }
        
        char *symbol = arg1;
        int qty = atoi(arg2);
        
        if (qty <= 0) {
            snprintf(response, sizeof(response), "ERR UNKNOWN %s\n", cmd);
            send(c->fd, response, strlen(response), 0);
            return;
        }

        // find the index of the stock  
        int stock_idx = -1;
        for (int i = 0; i < total_stock_count; i++) {
            if (strcmp(global_stocks[i].symbol, symbol) == 0) {
                stock_idx = i;
                break;
            }
        }

        if (stock_idx == -1) {
            snprintf(response, sizeof(response), "ERR UNKNOWN_SYMBOL\n");
            send(c->fd, response, strlen(response), 0);
            return;
        }

        double old_price = global_stocks[stock_idx].price;

        // find the index of the stock in the client's portfolio  
        int port_idx = -1;
        for (int i = 0; i < c->portfolio_count; i++) {
            if (strcmp(c->portfolio[i].symbol, symbol) == 0) {
                port_idx = i;
                break;
            }
        }

        if (strcmp(cmd, "BUY") == 0) {
            // add to portfolio or increase quantity  
            if (port_idx == -1) {
                strncpy(c->portfolio[c->portfolio_count].symbol, symbol, SYMBOL_LEN - 1);
                c->portfolio[c->portfolio_count].qty = qty;
                c->portfolio_count++;
            } else {
                c->portfolio[port_idx].qty += qty;
            }

            // update the price  
            global_stocks[stock_idx].price += (qty * 0.01);
            
            snprintf(response, sizeof(response), "OK BUY %s %d %.2f\n", symbol, qty, global_stocks[stock_idx].price);
            send(c->fd, response, strlen(response), 0);

            // log the transaction  
            printf("[SERVER] BUY username=%s symbol=%s qty=%d old_price=%.2f new_price=%.2f\n", 
                   c->username, symbol, qty, old_price, global_stocks[stock_idx].price);
            if (log_fp) {
                fprintf(log_fp, "[SERVER] BUY username=%s symbol=%s qty=%d old_price=%.2f new_price=%.2f\n", 
                        c->username, symbol, qty, old_price, global_stocks[stock_idx].price);
                fflush(log_fp);
            }

        } else { 
            // SELL process  
            if (port_idx == -1 || c->portfolio[port_idx].qty < qty) {
                snprintf(response, sizeof(response), "ERR INSUFFICIENT_SHARES\n");
                send(c->fd, response, strlen(response), 0);
                return;
            }

            // decrease the quantity  
            c->portfolio[port_idx].qty -= qty;
            
            // update the price and enforce minimum  
            global_stocks[stock_idx].price -= (qty * 0.01);
            if (global_stocks[stock_idx].price < 0.01) {
                global_stocks[stock_idx].price = 0.01;
            }

            snprintf(response, sizeof(response), "OK SELL %s %d %.2f\n", symbol, qty, global_stocks[stock_idx].price);
            send(c->fd, response, strlen(response), 0);

            // log the transaction  
            printf("[SERVER] SELL username=%s symbol=%s qty=%d old_price=%.2f new_price=%.2f\n", 
                   c->username, symbol, qty, old_price, global_stocks[stock_idx].price);
            if (log_fp) {
                fprintf(log_fp, "[SERVER] SELL username=%s symbol=%s qty=%d old_price=%.2f new_price=%.2f\n", 
                        c->username, symbol, qty, old_price, global_stocks[stock_idx].price);
                fflush(log_fp);
            }
        }

        // broadcast updated prices after trade with UDP  
        broadcast_prices(udp_fd, udp_port);
        printf("[SERVER] PRICE_BROADCAST trigger=TRADE\n");
        if (log_fp) {
            fprintf(log_fp, "[SERVER] PRICE_BROADCAST trigger=TRADE\n");
            fflush(log_fp);
        }
    }
    else if (strcmp(cmd, "PORTFOLIO") == 0) {
        if (strcmp(c->type, "ANALYST") == 0) {
            snprintf(response, sizeof(response), "ERR UNAUTHORIZED\n");
            send(c->fd, response, strlen(response), 0);
            return;
        }
        
        int has_stocks = 0;
        char port_data[512] = "OK PORTFOLIO ";
        
        for (int i = 0; i < c->portfolio_count; i++) {
            if (c->portfolio[i].qty > 0) {
                char item[64];
                if (has_stocks == 0) {
                    snprintf(item, sizeof(item), "%s:%d", c->portfolio[i].symbol, c->portfolio[i].qty);
                } else {
                    snprintf(item, sizeof(item), ",%s:%d", c->portfolio[i].symbol, c->portfolio[i].qty);
                }
                
                //prevend buffer overflow  
                if (strlen(port_data) + strlen(item) < sizeof(port_data) - 2) {
                    strcat(port_data, item);
                    has_stocks = 1;
                }
            }
        }
        
        if (has_stocks == 0) {
            snprintf(response, sizeof(response), "OK PORTFOLIO EMPTY\n");
        } else {
            strcat(port_data, "\n");
            strcpy(response, port_data);
        }
        
        send(c->fd, response, strlen(response), 0);
    }
    else if (strcmp(cmd, "PRICE") == 0) {
        // Check authorization  
        if (strcmp(c->type, "TRADER") == 0) {
            snprintf(response, sizeof(response), "ERR UNAUTHORIZED\n");
            send(c->fd, response, strlen(response), 0);
            return;
        }
        
        char *symbol = arg1;
        int stock_idx = -1;
        
        // Find the stock  
        for (int i = 0; i < total_stock_count; i++) {
            if (strcmp(global_stocks[i].symbol, symbol) == 0) {
                stock_idx = i;
                break;
            }
        }

        // Formulate response  
        if (stock_idx == -1) {
            snprintf(response, sizeof(response), "ERR UNKNOWN_SYMBOL\n");
        } else {
            snprintf(response, sizeof(response), "OK PRICE %s %.2f\n", symbol, global_stocks[stock_idx].price);
        }
        send(c->fd, response, strlen(response), 0);
    }
    else if (strcmp(cmd, "REPORT") == 0) {
        // Check authorization  
        if (strcmp(c->type, "TRADER") == 0) {
            snprintf(response, sizeof(response), "ERR UNAUTHORIZED\n");
            send(c->fd, response, strlen(response), 0);
            return;
        }
        
        char report_data[512] = "OK REPORT";
        
        // Append all stocks to the report string  
        for (int i = 0; i < total_stock_count; i++) {
            char item[64];
            snprintf(item, sizeof(item), " %s:%.2f", global_stocks[i].symbol, global_stocks[i].price);
            
            // Prevent buffer overflow (max TCP line length is 512 bytes)  
            if (strlen(report_data) + strlen(item) < sizeof(report_data) - 2) {
                strcat(report_data, item);
            }
        }
        strcat(report_data, "\n");
        send(c->fd, report_data, strlen(report_data), 0);
    }
    else if (strcmp(cmd, "LIST") == 0) {
        // Check authorization  
        if (strcmp(c->type, "TRADER") == 0) {
            snprintf(response, sizeof(response), "ERR UNAUTHORIZED\n");
            send(c->fd, response, strlen(response), 0);
            return;
        }
        
        char list_data[512] = "OK LIST ";
        int first_item = 1;
        
        // Iterate through clients to collect usernames  
        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (clients[i].fd > 0 && strlen(clients[i].username) > 0) {
                char item[64];
                if (first_item) {
                    snprintf(item, sizeof(item), "%s", clients[i].username);
                    first_item = 0;
                } else {
                    snprintf(item, sizeof(item), ",%s", clients[i].username);
                }
                
                // Prevent buffer overflow  
                if (strlen(list_data) + strlen(item) < sizeof(list_data) - 2) {
                    strcat(list_data, item);
                }
            }
        }
        strcat(list_data, "\n");
        send(c->fd, list_data, strlen(list_data), 0);
    }
    else {
        snprintf(response, sizeof(response), "ERR UNKNOWN %s\n", cmd);// Echo back the unknown command for clarity
        send(c->fd, response, strlen(response), 0);
    }
}


int main(int argc, char *argv[]) {
    
    int tcp_port = 0;
    int udp_port = 0;
    char *stock_file = NULL;
    char *log_file = NULL;
    int opt_val; // Changed from 'opt' to avoid shadowing  

    // Parse command-line arguments  
    while ((opt_val = getopt(argc, argv, "p:u:s:l:")) != -1) {
        switch (opt_val) {
            case 'p': tcp_port = atoi(optarg); break;
            case 'u': udp_port = atoi(optarg); break;
            case 's': stock_file = optarg; break;
            case 'l': log_file = optarg; break;
            default:
                fprintf(stderr, "Usage: %s -p <tcp_port> -u <udp_port> -s <stocks.txt> -l <logfile>\n", argv[0]);
                exit(EXIT_FAILURE);
        }
    }

    // Check if all required arguments are provided  
    if (tcp_port == 0 || udp_port == 0 || stock_file == NULL || log_file == NULL) {
        fprintf(stderr, "Missing or invalid parameters.\n");
        fprintf(stderr, "Usage: %s -p <tcp_port> -u <udp_port> -s <stocks.txt> -l <logfile>\n", argv[0]);
        exit(EXIT_FAILURE);
    }

    // Open log file (append mode)  
    FILE *log_fp = fopen(log_file, "a");
    if (!log_fp) {
        perror("Failed to open log file");
        exit(EXIT_FAILURE);
    }

    // Load stocks from file  
    FILE *stock_fp = fopen(stock_file, "r");
    if (!stock_fp) {
        perror("Failed to open stock file");
        exit(EXIT_FAILURE);
    }

    char line[256];
    while (fgets(line, sizeof(line), stock_fp) && total_stock_count < MAX_STOCKS) {
        char sym[32];
        double pr;
        // Read symbol and price. Skip invalid formatted lines silently  
        if (sscanf(line, "%s %lf", sym, &pr) == 2) {
            strncpy(global_stocks[total_stock_count].symbol, sym, SYMBOL_LEN - 1);
            global_stocks[total_stock_count].symbol[SYMBOL_LEN - 1] = '\0';
            global_stocks[total_stock_count].price = pr;
            total_stock_count++;
        }
    }
    fclose(stock_fp);

    // Initialize clients array  
    for (int i = 0; i < MAX_CLIENTS; i++) {
        clients[i].fd = -1;
    }

    // Print start log to both stdout and log file  
    printf("[SERVER] SERVER_START tcp_port=%d udp_port=%d stocks=%d\n", tcp_port, udp_port, total_stock_count);
    fprintf(log_fp, "[SERVER] SERVER_START tcp_port=%d udp_port=%d stocks=%d\n", tcp_port, udp_port, total_stock_count);
    fflush(log_fp);

    // 1. Setup Signal Handler for SIGINT  
    struct sigaction sa;
    sa.sa_handler = handle_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);

    // 2. Setup TCP Server Socket  
    int tcp_server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (tcp_server_fd < 0) {
        perror("TCP socket creation failed");
        exit(EXIT_FAILURE);
    }
    
    // SO_REUSEADDR prevents "Address already in use" error upon quick restart  
    int opt_reuse = 1; // Changed from 'opt' to 'opt_reuse' to avoid shadowing the previous variable
    setsockopt(tcp_server_fd, SOL_SOCKET, SO_REUSEADDR, &opt_reuse, sizeof(opt_reuse));

    struct sockaddr_in tcp_addr;
    memset(&tcp_addr, 0, sizeof(tcp_addr));
    tcp_addr.sin_family = AF_INET;
    tcp_addr.sin_addr.s_addr = INADDR_ANY;
    tcp_addr.sin_port = htons(tcp_port);

    if (bind(tcp_server_fd, (struct sockaddr *)&tcp_addr, sizeof(tcp_addr)) < 0) {
        perror("TCP bind failed");
        exit(EXIT_FAILURE);
    }
    
    // Listen for incoming connections (queue size 10)  
    if (listen(tcp_server_fd, 10) < 0) {
        perror("TCP listen failed");
        exit(EXIT_FAILURE);
    }

    // 3. Setup UDP Broadcast Socket  
    int udp_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (udp_fd < 0) {
        perror("UDP socket creation failed");
        exit(EXIT_FAILURE);
    }

    // Enable broadcast permission on the UDP socket  
    int broadcast_enable = 1;
    setsockopt(udp_fd, SOL_SOCKET, SO_BROADCAST, &broadcast_enable, sizeof(broadcast_enable));

    struct sockaddr_in udp_addr;
    memset(&udp_addr, 0, sizeof(udp_addr));
    udp_addr.sin_family = AF_INET;
    udp_addr.sin_addr.s_addr = inet_addr("255.255.255.255");
    udp_addr.sin_port = htons(udp_port);

    // 4. Select Loop Initialization  
    fd_set read_fds;
    int max_fd;

    // Initialize tracking for the 5-second periodic UDP broadcast  
    struct timespec last_broadcast_time;
    clock_gettime(CLOCK_MONOTONIC, &last_broadcast_time);

    // Main I/O Multiplexing Loop  
    while (!shutdown_flag) {
        FD_ZERO(&read_fds);
        FD_SET(tcp_server_fd, &read_fds);
        max_fd = tcp_server_fd;
        
        // Add active clients to read_fds  
        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (clients[i].fd > 0) {
                FD_SET(clients[i].fd, &read_fds);
                if (clients[i].fd > max_fd) {
                    max_fd = clients[i].fd;
                }
            }
        }

        // Calculate remaining time for the 5-second periodic broadcast  
        struct timespec current_time;
        clock_gettime(CLOCK_MONOTONIC, &current_time);
        
        double elapsed = (current_time.tv_sec - last_broadcast_time.tv_sec) + 
                         (current_time.tv_nsec - last_broadcast_time.tv_nsec) / 1e9;
        
        struct timeval timeout;
        if (elapsed >= 5.0) {
            // Timeout is reached, trigger immediately  
            timeout.tv_sec = 0;
            timeout.tv_usec = 0;
        } else {
            // Calculate remaining time to wait in select()  
            double remaining = 5.0 - elapsed;
            timeout.tv_sec = (int)remaining;
            timeout.tv_usec = (int)((remaining - timeout.tv_sec) * 1e6);
        }

        // Wait for activity on any file descriptor or until timeout  
        int activity = select(max_fd + 1, &read_fds, NULL, NULL, &timeout);

        if (activity < 0 && errno != EINTR) {
            perror("Select error");
            break;
        }

        // Check if shutdown was triggered during select()  
        if (shutdown_flag) {
            break;
        }

        // Handle Periodic UDP Broadcast  
        clock_gettime(CLOCK_MONOTONIC, &current_time);
        elapsed = (current_time.tv_sec - last_broadcast_time.tv_sec) + 
                  (current_time.tv_nsec - last_broadcast_time.tv_nsec) / 1e9;
        
        if (elapsed >= 5.0) {
            broadcast_prices(udp_fd, udp_port);
            // Log the periodic broadcast event  
            printf("[SERVER] PRICE_BROADCAST trigger=PERIODIC\n");
            if (log_fp) {
                fprintf(log_fp, "[SERVER] PRICE_BROADCAST trigger=PERIODIC\n");
                fflush(log_fp);
            }
            
            // Reset the timer  
            clock_gettime(CLOCK_MONOTONIC, &last_broadcast_time);
        }

        // Handle Network Activity  
        if (activity > 0) {
            // 1. New incoming TCP connection  
            if (FD_ISSET(tcp_server_fd, &read_fds)) {
                struct sockaddr_in client_addr;
                socklen_t client_len = sizeof(client_addr);
                int new_socket = accept(tcp_server_fd, (struct sockaddr *)&client_addr, &client_len);
                
                if (new_socket < 0) {
                    perror("Accept failed");
                } else {
                    // Log connection  
                    char *client_ip = inet_ntoa(client_addr.sin_addr);
                    printf("[SERVER] CLIENT_CONNECTED fd=%d ip=%s\n", new_socket, client_ip);
                    fprintf(log_fp, "[SERVER] CLIENT_CONNECTED fd=%d ip=%s\n", new_socket, client_ip);
                    fflush(log_fp);

                    // Find an empty slot in the clients array  
                    int added = 0;
                    for (int i = 0; i < MAX_CLIENTS; i++) {
                        if (clients[i].fd == -1) {
                            clients[i].fd = new_socket;
                            clients[i].buf_len = 0;
                            memset(clients[i].username, 0, sizeof(clients[i].username));
                            memset(clients[i].type, 0, sizeof(clients[i].type));
                            clients[i].portfolio_count = 0;
                            added = 1;
                            break;
                        }
                    }
                    
                    // If max clients reached, reject connection  
                    if (!added) {
                        fprintf(stderr, "Max clients reached. Rejecting connection.\n");
                        close(new_socket);
                    }
                }
            }

            // 2. Data from existing TCP clients  
            for (int i = 0; i < MAX_CLIENTS; i++) {
                if (clients[i].fd > 0 && FD_ISSET(clients[i].fd, &read_fds)) {
                    char temp_buf[512];
                    int bytes_read = recv(clients[i].fd, temp_buf, sizeof(temp_buf), 0);

                    if (bytes_read <= 0) {
                        // Disconnect or error  
                        char *reason = (bytes_read == 0) ? "QUIT" : "hangup";
                        char *uname = (strlen(clients[i].username) > 0) ? clients[i].username : "UNKNOWN";
                        
                        printf("[SERVER] CLIENT_DISCONNECTED username=%s reason=%s\n", uname, reason);
                        if (log_fp) {
                            fprintf(log_fp, "[SERVER] CLIENT_DISCONNECTED username=%s reason=%s\n", uname, reason);
                            fflush(log_fp);
                        }
                        
                        close(clients[i].fd);
                        clients[i].fd = -1;
                    } else {
                        // Check for buffer overflow (ERR TOOLONG)  
                        int space_left = sizeof(clients[i].line_buf) - clients[i].buf_len - 1; // -1 for null terminator  
                        
                        if (bytes_read > space_left) {
                            char *err_msg = "ERR TOOLONG\n";
                            send(clients[i].fd, err_msg, strlen(err_msg), 0);
                            clients[i].buf_len = 0; // Reset buffer  
                            continue;
                        }

                        // Append received data to client's line buffer  
                        memcpy(clients[i].line_buf + clients[i].buf_len, temp_buf, bytes_read);
                        clients[i].buf_len += bytes_read;
                        clients[i].line_buf[clients[i].buf_len] = '\0';

                        // Process all complete lines ending with '\n'  
                        char *newline_ptr;
                        while ((newline_ptr = strchr(clients[i].line_buf, '\n')) != NULL) {
                            *newline_ptr = '\0'; // Replace '\n' with null terminator to isolate the string  
                            
                            char command[512];
                            strcpy(command, clients[i].line_buf);

                            // Process the extracted command  
                            handle_client_command(i, command, log_fp, udp_fd, udp_port);

                            // Shift the remaining buffer left  
                            int line_len = (newline_ptr - clients[i].line_buf) + 1;
                            int remaining = clients[i].buf_len - line_len;
                            memmove(clients[i].line_buf, newline_ptr + 1, remaining);
                            clients[i].buf_len = remaining;
                            clients[i].line_buf[clients[i].buf_len] = '\0';
                        }
                    }
                }
            }
        }
    }
       
    

    // 5. Graceful Cleanup Sequence  
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i].fd != -1) {
            char *msg = "SERVER_SHUTDOWN\n";
            send(clients[i].fd, msg, strlen(msg), 0);
            close(clients[i].fd);
            clients[i].fd = -1;
        }
    }
    
    close(tcp_server_fd);
    close(udp_fd);
    
    // Log shutdown correctly (clients=0 required by doc)  
    printf("[SERVER] SHUTDOWN signal=SIGINT\n");
    printf("[SERVER] CLEANUP_DONE clients=0\n");
    // Log the shutdown event  
    if (log_fp) {
        fprintf(log_fp, "[SERVER] SHUTDOWN signal=SIGINT\n");
        fprintf(log_fp, "[SERVER] CLEANUP_DONE clients=0\n");
        fclose(log_fp);
    }
    
    
    return 0;
}