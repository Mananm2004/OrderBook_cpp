#include <iostream>
#include <map>
#include <list>
#include <unordered_map>
#include <cstdint>
#include <chrono>
#include <string>
#include <stdexcept>
#include <algorithm>

// ======================= BASIC TYPES ==========================

enum class Side : uint8_t {
    Buy,
    Sell
};

inline const char* to_string(Side s) noexcept {
    return (s == Side::Buy) ? "BUY" : "SELL";
}

using OrderId  = uint64_t;
using Quantity = uint64_t;
using Price    = double;

// ======================= ORDER STRUCT ==========================

struct Order {
    OrderId id;
    Side side;
    Price price;
    Quantity quantity;
    std::chrono::steady_clock::time_point timestamp;

    Order(OrderId id_, Side s, Price p, Quantity q)
        : id(id_), side(s), price(p), quantity(q),
          timestamp(std::chrono::steady_clock::now()) {}
};

// FIFO queue of orders at one price level
using OrderList = std::list<Order>;

// To allow O(1) cancel: order ID → (price level, iterator)
struct OrderRef {
    Side side;
    Price price;
    OrderList::iterator it;
};

// Simple trade event struct
struct Trade {
    OrderId taker_id;
    OrderId maker_id;
    Side taker_side;
    Price price;
    Quantity qty;
};

// ======================= PRICE LEVEL STRUCTURES ==========================

// Bids = highest price first
using BidSide = std::map<Price, OrderList, std::greater<Price>>;

// Asks = lowest price first
using AskSide = std::map<Price, OrderList, std::less<Price>>;

// ======================= ORDERBOOK CLASS ==========================

class OrderBook {
public:
    using TradeCallback = void(*)(const Trade&);

    explicit OrderBook(TradeCallback cb = nullptr)
        : trade_callback_(cb) {}

    // ----------- ADD ORDER --------------
    OrderId add_order(Side side, Price price, Quantity qty) {
        if (qty == 0)
            throw std::invalid_argument("Quantity must be > 0");

        OrderId id = next_order_id_++;
        Order incoming(id, side, price, qty);

        if (side == Side::Buy)
            match_buy(incoming);
        else
            match_sell(incoming);

        if (incoming.quantity > 0)
            add_to_book(incoming);

        return id;
    }

    // ----------- CANCEL ORDER --------------
    bool cancel_order(OrderId id) {
        auto it = index_.find(id);
        if (it == index_.end())
            return false;

        OrderRef ref = it->second;

        if (ref.side == Side::Buy) {
            auto lvl = bids_.find(ref.price);
            if (lvl != bids_.end()) {
                lvl->second.erase(ref.it);
                if (lvl->second.empty()) bids_.erase(lvl);
            }
        } else {
            auto lvl = asks_.find(ref.price);
            if (lvl != asks_.end()) {
                lvl->second.erase(ref.it);
                if (lvl->second.empty()) asks_.erase(lvl);
            }
        }

        index_.erase(id);
        return true;
    }

    // ----------- MODIFY ORDER --------------
    OrderId modify_order(OrderId id, Price new_price, Quantity new_qty) {
        auto it = index_.find(id);
        if (it == index_.end()) {
            std::cerr << "modify_order: order not found\n";
            return 0;
        }

        Side side = it->second.side;

        cancel_order(id);
        return add_order(side, new_price, new_qty);
    }

    // ----------- PRINT BOOK --------------
    void print_book(size_t depth = 5) const {
        std::cout << "\n==== ORDER BOOK ====\n";

        std::cout << "ASKS (lowest first):\n";
        size_t c = 0;
        for (auto& [price, orders] : asks_) {
            if (orders.empty()) continue;
            Quantity total = 0;
            for (auto& o : orders) total += o.quantity;
            std::cout << "  " << price << " x " << total << "\n";
            if (++c >= depth) break;
        }

        std::cout << "BIDS (highest first):\n";
        c = 0;
        for (auto& [price, orders] : bids_) {
            if (orders.empty()) continue;
            Quantity total = 0;
            for (auto& o : orders) total += o.quantity;
            std::cout << "  " << price << " x " << total << "\n";
            if (++c >= depth) break;
        }
        std::cout << "====================\n";
    }

private:

    // ================= MATCHING LOGIC ===================

    void match_buy(Order& incoming) {
        while (incoming.quantity > 0 && !asks_.empty()) {
            Price best_ask = asks_.begin()->first;
            if (incoming.price < best_ask) break; // no cross

            auto lvl_it = asks_.begin();
            OrderList& lst = lvl_it->second;

            while (!lst.empty() && incoming.quantity > 0) {
                Order& maker = lst.front();
                Quantity traded = std::min(incoming.quantity, maker.quantity);

                maker.quantity -= traded;
                incoming.quantity -= traded;

                emit_trade(incoming.id, maker.id, Side::Buy, best_ask, traded);

                if (maker.quantity == 0) {
                    index_.erase(maker.id);
                    lst.pop_front();
                }
            }

            if (lst.empty())
                asks_.erase(lvl_it);
        }
    }

    void match_sell(Order& incoming) {
        while (incoming.quantity > 0 && !bids_.empty()) {
            Price best_bid = bids_.begin()->first;
            if (incoming.price > best_bid) break; // no cross

            auto lvl_it = bids_.begin();
            OrderList& lst = lvl_it->second;

            while (!lst.empty() && incoming.quantity > 0) {
                Order& maker = lst.front();
                Quantity traded = std::min(incoming.quantity, maker.quantity);

                maker.quantity -= traded;
                incoming.quantity -= traded;

                emit_trade(incoming.id, maker.id, Side::Sell, best_bid, traded);

                if (maker.quantity == 0) {
                    index_.erase(maker.id);
                    lst.pop_front();
                }
            }

            if (lst.empty())
                bids_.erase(lvl_it);
        }
    }

    // ================= INSERT INTO BOOK ===================

    void add_to_book(const Order& o) {
        if (o.side == Side::Buy) {
            auto& lst = bids_[o.price];
            lst.push_back(o);
            auto it = std::prev(lst.end());
            index_[o.id] = OrderRef{o.side, o.price, it};
        } else {
            auto& lst = asks_[o.price];
            lst.push_back(o);
            auto it = std::prev(lst.end());
            index_[o.id] = OrderRef{o.side, o.price, it};
        }
    }

    // ================= TRADE EMISSION ===================

    void emit_trade(OrderId taker, OrderId maker, Side s, Price p, Quantity q) const {
        Trade t{taker, maker, s, p, q};

        if (trade_callback_) trade_callback_(t);
        else {
            std::cout << "TRADE: taker=" << taker
                      << " maker=" << maker
                      << " side="  << to_string(s)
                      << " price=" << p
                      << " qty="   << q << "\n";
        }
    }

private:
    BidSide bids_;
    AskSide asks_;

    std::unordered_map<OrderId, OrderRef> index_;

    OrderId next_order_id_ = 1;

    TradeCallback trade_callback_;
};

// ======================= DEMO CALLBACK ==========================

void on_trade(const Trade& t) {
    std::cout << "[CALLBACK] TRADE: taker=" << t.taker_id
              << " maker=" << t.maker_id
              << " side="  << to_string(t.taker_side)
              << " price=" << t.price
              << " qty="   << t.qty << "\n";
}

// ======================= MAIN (EXAMPLE) ==========================

int main() {
    OrderBook book(&on_trade);

    // Add some SELL orders
    book.add_order(Side::Sell, 101.0, 100);
    book.add_order(Side::Sell, 102.0, 50);
    book.add_order(Side::Sell, 103.0, 75);

    // Add some BUY orders
    book.add_order(Side::Buy, 99.0, 80);
    book.add_order(Side::Buy, 98.0, 120);

    book.print_book();

    std::cout << "\nIncoming BUY 101 x 150\n";
    book.add_order(Side::Buy, 101.0, 150);

    book.print_book();

    return 0;
}
