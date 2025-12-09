# HFT Limit Order Book Simulation

![C++](https://img.shields.io/badge/C++-17-blue.svg) ![License](https://img.shields.io/badge/License-MIT-green.svg) ![Status](https://img.shields.io/badge/Status-Prototype-orange.svg)

A high-performance, multi-threaded Limit Order Book (LOB) matching engine written in C++. This project simulates the core functionality of a financial exchange, featuring strict **Price-Time Priority** matching, thread-safe concurrency, and a decoupled market data broadcast system.

## 🚀 Key Features

- **Core Matching Engine:** Implements standard Price-Time Priority (FIFO) using `std::map` for price ordering and `std::list` for time priority.
- **Thread Safety:** robust concurrency control using `std::mutex`, `std::lock_guard`, and `std::atomic` to handle simultaneous order submissions.
- **Memory Management:** extensive use of `std::shared_ptr` and `std::make_shared` for safe, automated memory handling.
- **Architecture:** Implements the **Observer Pattern** to decouple the critical path (matching) from the reporting path (broadcasting).
- **Market Data Simulation:** Includes a threaded `MarketDataPublisher` that mimics a WebSocket server pushing JSON updates to clients.

## 🛠️ System Architecture

The system is designed to minimize latency on the matching thread. Trade execution triggers an asynchronous event to the Publisher, ensuring the engine remains responsive.

```mermaid
graph TD
    A[Trader Threads] -->|Submit Order| B(OrderBook Engine)
    B -->|Lock| C{Matching Logic}
    C -->|Match Found| D[Update Order State]
    C -->|No Match| E[Add to Book]
    D -->|Notify| F[Observer Interface]
    F -->|Push Event| G[MarketDataPublisher Queue]
    G -->|Async Broadcast| H[Simulated WebSocket Client]
```
