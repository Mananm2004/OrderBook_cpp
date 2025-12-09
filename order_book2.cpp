#include <iostream>
#include <map>
#include <unordered_map>
#include <vector>
#include <string>
#include <memory>
#include <mutex>
#include <thread>
#include <list>
#include <iomanip>
#include <atomic>

// --- Definitions ---

enum class Side
{
    Buy,
    Sell
};

enum class OrderType
{
    Limit,
    Market
};

using OrderID = int;
using Price = double;
using Quantity = double;

// --- Order Structure ---

struct Order
{
    OrderID id;
    Side side;
    OrderType type;
    Price price;
    Quantity quantity;
    Quantity initialQuantity;

    Order(OrderID _id, Side _side, OrderType _type, Price _price, Quantity _qty)
        : id(_id), side(_side), type(_type), price(_price), quantity(_qty), initialQuantity(_qty) {}
};

// --- Order Book Class ---

class OrderBook
{
private:
    // Bids: Sorted high to low (Best bid is first)
    // Asks: Sorted low to high (Best ask is first)
    // Value is a list of shared pointers to maintain Time Priority (FIFO)
    std::map<Price, std::list<std::shared_ptr<Order>>, std::greater<Price>> bids;
    std::map<Price, std::list<std::shared_ptr<Order>>, std::less<Price>> asks;

    // Fast lookup for cancellations
    std::unordered_map<OrderID, std::shared_ptr<Order>> orderLookup;

    // Mutex for Thread Safety
    mutable std::mutex bookMutex;

    // Atomic counter for unique IDs
    std::atomic<OrderID> nextOrderId{1};

public:
    OrderBook() = default;

    // Disable copying to prevent accidental mutex copying
    OrderBook(const OrderBook &) = delete;
    OrderBook &operator=(const OrderBook &) = delete;

    /**
     * Submit a new order to the book.
     * It attempts to match immediately (for Market or cross-Limit orders).
     * Any remainder is added to the book (if Limit).
     */
    OrderID addOrder(Side side, OrderType type, Price price, Quantity quantity)
    {
        std::lock_guard<std::mutex> lock(bookMutex);

        auto order = std::make_shared<Order>(nextOrderId++, side, type, price, quantity);

        // 1. Attempt to Match
        if (side == Side::Buy)
        {
            matchOrders(order, asks);
        }
        else
        {
            matchOrders(order, bids);
        }

        // 2. Add remaining liquidity to book (Only if Limit order)
        if (order->quantity > 0 && type == OrderType::Limit)
        {
            if (side == Side::Buy)
            {
                bids[price].push_back(order);
            }
            else
            {
                asks[price].push_back(order);
            }
            orderLookup[order->id] = order;
        }

        return order->id;
    }

    /**
     * Cancels an order by ID.
     */
    bool cancelOrder(OrderID id)
    {
        std::lock_guard<std::mutex> lock(bookMutex);

        auto it = orderLookup.find(id);
        if (it == orderLookup.end())
        {
            return false; // Order not found
        }

        std::shared_ptr<Order> order = it->second;

        // Remove from the map of price levels
        if (order->side == Side::Buy)
        {
            removeFromMap(bids, order->price, id);
        }
        else
        {
            removeFromMap(asks, order->price, id);
        }

        orderLookup.erase(it);
        return true;
    }

    /**
     * Prints a snapshot of the current book state.
     */
    void printBook() const
    {
        std::lock_guard<std::mutex> lock(bookMutex);

        std::cout << "\n--- Order Book Snapshot ---\n";

        std::cout << "ASKS (Sells):\n";
        // Iterate backwards through asks to show highest price first (visually stacking up)
        for (auto it = asks.rbegin(); it != asks.rend(); ++it)
        {
            Price p = it->first;
            Quantity totalQty = 0;
            for (const auto &ord : it->second)
                totalQty += ord->quantity;
            std::cout << "  Price: " << std::setw(6) << p << " | Qty: " << totalQty << "\n";
        }

        std::cout << "---------------------------\n";

        std::cout << "BIDS (Buys):\n";
        for (const auto &[price, orderList] : bids)
        {
            Quantity totalQty = 0;
            for (const auto &ord : orderList)
                totalQty += ord->quantity;
            std::cout << "  Price: " << std::setw(6) << price << " | Qty: " << totalQty << "\n";
        }
        std::cout << "---------------------------\n";
    }

private:
    /**
     * Matching Engine Logic
     * Template used to handle both Ask Map and Bid Map types generically.
     */
    template <typename MapType>
    void matchOrders(std::shared_ptr<Order> incomingOrder, MapType &bookSide)
    {
        auto it = bookSide.begin();

        while (it != bookSide.end() && incomingOrder->quantity > 0)
        {
            Price bestPrice = it->first;
            auto &orderList = it->second;

            // Check Price Check:
            // For Buy: Incoming Price >= Best Ask Price
            // For Sell: Incoming Price <= Best Bid Price
            bool priceMatch = (incomingOrder->side == Side::Buy) ? (incomingOrder->price >= bestPrice) : (incomingOrder->price <= bestPrice);

            // If Market order, ignore price check (treat as infinite willingness)
            if (incomingOrder->type == OrderType::Market)
                priceMatch = true;

            if (!priceMatch)
                break; // No more matching possible

            // Match against orders in the list (Time Priority)
            auto listIt = orderList.begin();
            while (listIt != orderList.end() && incomingOrder->quantity > 0)
            {
                std::shared_ptr<Order> bookOrder = *listIt;

                Quantity tradeQty = std::min(incomingOrder->quantity, bookOrder->quantity);

                // Execute Trade (In a real system, you would emit a Trade Event here)
                std::cout << "[TRADE] " << tradeQty << " @ " << bestPrice << std::endl;

                incomingOrder->quantity -= tradeQty;
                bookOrder->quantity -= tradeQty;

                // If book order is filled, remove it
                if (bookOrder->quantity == 0)
                {
                    orderLookup.erase(bookOrder->id);
                    listIt = orderList.erase(listIt);
                }
                else
                {
                    ++listIt;
                }
            }

            // If level is empty, remove it
            if (orderList.empty())
            {
                it = bookSide.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    template <typename MapType>
    void removeFromMap(MapType &map, Price price, OrderID id)
    {
        auto it = map.find(price);
        if (it != map.end())
        {
            auto &list = it->second;
            // Linear search in list (OK for small lists, otherwise use secondary index)
            list.remove_if([id](const std::shared_ptr<Order> &o)
                           { return o->id == id; });

            if (list.empty())
            {
                map.erase(it);
            }
        }
    }
};

// --- Main Simulation ---

void traderThread(OrderBook &book, int id)
{
    // Simulate some trading activity
    if (id % 2 == 0)
    {
        book.addOrder(Side::Buy, OrderType::Limit, 100.0 + id, 10.0);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        book.addOrder(Side::Buy, OrderType::Limit, 101.0, 5.0);
    }
    else
    {
        book.addOrder(Side::Sell, OrderType::Limit, 102.0 + id, 10.0);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        book.addOrder(Side::Sell, OrderType::Market, 0.0, 5.0); // Market sell
    }
}

int main()
{
    OrderBook book;
    std::cout << "Initializing Order Book...\n";

    // 1. Pre-populate book
    book.addOrder(Side::Sell, OrderType::Limit, 105.0, 100);
    book.addOrder(Side::Sell, OrderType::Limit, 104.0, 50);
    book.addOrder(Side::Buy, OrderType::Limit, 100.0, 20);
    book.addOrder(Side::Buy, OrderType::Limit, 101.0, 60);

    book.printBook();

    // 2. Multithreaded stress test
    std::cout << "\nStarting concurrent traders...\n";
    std::vector<std::thread> traders;
    for (int i = 0; i < 4; ++i)
    {
        traders.emplace_back(traderThread, std::ref(book), i);
    }

    for (auto &t : traders)
        t.join();

    // 3. Final state
    book.printBook();

    return 0;
}