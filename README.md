Markdown
# Concurrent Stock Exchange Simulator

A highly concurrent, purely single-threaded stock exchange simulator written in C. This project was developed to demonstrate advanced UNIX systems programming concepts, including I/O multiplexing, simultaneous handling of TCP and UDP sockets, and robust partial read/write buffer management.

## 🚀 Features
* **Single-Threaded Multiplexing:** Manages active TCP client connections (Traders and Analysts) and a UDP broadcast socket within a single `select()` loop without relying on multi-threading.
* **Dual Protocol Architecture:** * Uses **TCP** for reliable, bidirectional command processing (BUY, SELL, REPORT, LIST).
  * Uses **UDP** for real-time, fire-and-forget price broadcasts to Ticker clients.
* **Dynamic Event Scheduling:** Implements a strict 5-second periodic UDP broadcast mechanism dynamically integrated into the `select()` timeout parameter, avoiding blocking `sleep()` calls.
* **Memory & State Safety:** Achieves zero memory leaks (verified by Valgrind) and resilient state cleanup upon unexpected client disconnects (e.g., `kill -9`). Handles TCP packet fragmentation using custom character buffers and `memmove()` shifts.

## 🏗️ System Components
The system consists of four distinct applications:
1. **ServerTrd (The Exchange):** The core engine. Loads initial stock data, maintains client states and portfolios, processes trades, and broadcasts dynamic price updates.
2. **trader (TCP Client):** Connects to the server to buy/sell shares and view their personal portfolio.
3. **analyst (TCP Client):** Connects to the server to query specific stock prices, request full market snapshots, and view active users.
4. **ticker (UDP Client):** A read-only listener that captures and displays real-time price changes broadcasted by the server.

## 🛠️ Build Instructions
This project conforms strictly to the C11 standard (`-std=c11`) and POSIX.1-2008 specifications. 

To compile all applications (Server, Trader, Analyst, Ticker), run:
```bash
make
To clean the build artifacts, run:

Bash
make clean
💻 Usage Example
1. Start the Server:

Bash
./ServerTrd -p 8080 -u 8081 -s stocks.txt -l server.log
2. Start a Ticker (UDP Listener):

Bash
./ticker 8081
3. Connect a Trader:

Bash
./trader 127.0.0.1 8080 alice
# Terminal input: BUY AAPL 100
4. Connect an Analyst:

Bash
./analyst 127.0.0.1 8080 bob
# Terminal input: REPORT