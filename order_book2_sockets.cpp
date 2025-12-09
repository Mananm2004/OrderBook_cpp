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
#include <queue>
#include <condition_variable>
#include <sstream>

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

// --- Interface for Market Data ---

// Abstract base class (Interface)
class IMarketDataListener
{
public:
    virtual void onTrade(OrderID buyOrderId, OrderID sellOrderId, Price price, Quantity quantity) = 0;
    virtual void onOrderAdded(OrderID orderId, Side side, Price price, Quantity quantity) = 0;
    virtual ~IMarketDataListener() = default;
};

// --- Mock WebSocket Publisher (Thread-Safe) ---

class MarketDataPublisher : public IMarketDataListener
{
private:
    std::queue<std::string> messageQueue;
    std::mutex queueMutex;
    std::condition_variable cv;
    std::atomic<bool> running{true};
    std::thread broadcastThread;

public:
    MarketDataPublisher()
    {
        // Start the background broadcasting thread
        broadcastThread = std::thread(&MarketDataPublisher::processQueue, this);
    }

    ~MarketDataPublisher()
    {
        running = false;
        cv.notify_all();
        if (broadcastThread.joinable())
            broadcastThread.join();
    }

    // --- Implementation of Listener Interface ---

    void onTrade(OrderID buyOrderId, OrderID sellOrderId, Price price, Quantity quantity) override
    {
        std::stringstream ss;
        ss << "{ \"type\": \"TRADE\", \"price\": " << price
           << ", \"qty\": " << quantity
           << ", \"buy_oid\": " << buyOrderId
           << ", \"sell_oid\": " << sellOrderId << " }";
        enqueueMessage(ss.str());
    }

    void onOrderAdded(OrderID orderId, Side side, Price price, Quantity quantity) override
    {
        std::stringstream ss;
        ss << "{ \"type\": \"NEW_ORDER\", \"side\": \"" << (side == Side::Buy ? "BUY" : "SELL")
           << "\", \"id\": " << orderId
           << ", \"price\": " << price
           << ", \"qty\": " << quantity << " }";
        enqueueMessage(ss.str());
    }

private:
    void enqueueMessage(const std::string &msg)
    {
        std::lock_guard<std::mutex> lock(queueMutex);
        messageQueue.push(msg);
        cv.notify_one(); // Wake up the broadcaster
    }

    void processQueue()
    {
        while (running)
        {
            std::unique_lock<std::mutex> lock(queueMutex);

            // Wait until queue has data or we are stopping
            cv.wait(lock, [this]
                    { return !messageQueue.empty() || !running; });

            while (!messageQueue.empty())
            {
                std::string msg = messageQueue.front();
                messageQueue.pop();

                // Release lock before "sending" to avoid holding up producers during I/O
                lock.unlock();

                // SIMULATION: Send to WebSocket clients
                std::cout << ">>> [WS BROADCAST]: " << msg << std::endl;

                lock.lock(); // Re-acquire lock for next iteration
            }
        }
    }
};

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
    std::map<Price, std::list<std::shared_ptr<Order>>, std::greater<Price>> bids;
    std::map<Price, std::list<std::shared_ptr<Order>>, std::less<Price>> asks;
    std::unordered_map<OrderID, std::shared_ptr<Order>> orderLookup;

    mutable std::mutex bookMutex;
    std::atomic<OrderID> nextOrderId{1};

    // Pointer to our event listener (Publisher)
    std::shared_ptr<IMarketDataListener> listener;

public:
    // Initialize with a listener (optional)
    explicit OrderBook(std::shared_ptr<IMarketDataListener> _listener = nullptr)
        : listener(_listener) {}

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

        // 2. Add remaining liquidity to book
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

            // Notify Listener: New Liquidity Added
            if (listener)
            {
                listener->onOrderAdded(order->id, side, price, order->quantity);
            }
        }

        return order->id;
    }

    // (cancelOrder and printBook omitted for brevity, assume same as previous)

private:
    template <typename MapType>
    void matchOrders(std::shared_ptr<Order> incomingOrder, MapType &bookSide)
    {
        auto it = bookSide.begin();

        while (it != bookSide.end() && incomingOrder->quantity > 0)
        {
            Price bestPrice = it->first;
            auto &orderList = it->second;

            bool priceMatch = (incomingOrder->side == Side::Buy) ? (incomingOrder->price >= bestPrice) : (incomingOrder->price <= bestPrice);

            if (incomingOrder->type == OrderType::Market)
                priceMatch = true;
            if (!priceMatch)
                break;

            auto listIt = orderList.begin();
            while (listIt != orderList.end() && incomingOrder->quantity > 0)
            {
                std::shared_ptr<Order> bookOrder = *listIt;
                Quantity tradeQty = std::min(incomingOrder->quantity, bookOrder->quantity);

                // --- EXECUTION ---
                incomingOrder->quantity -= tradeQty;
                bookOrder->quantity -= tradeQty;

                // Notify Listener: Trade Occurred
                if (listener)
                {
                    // Determine which is buy/sell ID for the event
                    OrderID buyId = (incomingOrder->side == Side::Buy) ? incomingOrder->id : bookOrder->id;
                    OrderID sellId = (incomingOrder->side == Side::Sell) ? incomingOrder->id : bookOrder->id;
                    listener->onTrade(buyId, sellId, bestPrice, tradeQty);
                }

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
};

// --- Main Simulation ---

int main()
{
    // 1. Create the Publisher (simulated WebSocket server)
    auto publisher = std::make_shared<MarketDataPublisher>();

    // 2. Create OrderBook, injecting the publisher
    OrderBook book(publisher);

    std::cout << "Engine Start. Incoming Orders...\n";

    // Scenario:
    // User A places a Sell Limit at 100
    book.addOrder(Side::Sell, OrderType::Limit, 100.0, 10.0);

    // User B places a Sell Limit at 101
    book.addOrder(Side::Sell, OrderType::Limit, 101.0, 50.0);

    // User C comes in with a Market Buy for 15 units
    // This should eat all of User A (10 units) and 5 units of User B
    // You should see two trade messages broadcasted
    std::cout << "\n--- Submitting Market Buy Order ---\n";
    book.addOrder(Side::Buy, OrderType::Market, 0.0, 15.0);

    // Give the background thread a moment to flush the queue to console
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    std::cout << "\nSimulation Complete.\n";
    return 0;
}