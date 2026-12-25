#pragma once
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace paper_signal {
struct Signal {
    std::string strategy, symbol, action, direction, signalTimeIso;
    double underlyingPrice{}, score{};
};
inline std::string Escape(std::string_view value) {
    std::string out = "\"";
    constexpr char digits[] = "0123456789abcdef";
    for (unsigned char c : value) {
        if(c=='"'||c=='\\') { out+='\\'; out+=static_cast<char>(c); }
        else if(c<32) { out+="\\u00"; out+=digits[c>>4]; out+=digits[c&15]; }
        else out+=static_cast<char>(c);
    }
    return out+"\"";
}
// Directional signals are one event per underlying/bar, irrespective of AFL
// strategy or direction. The server additionally normalizes symbol and UTC time.
inline std::string Identity(const Signal& s) {
    if(s.action=="AflBuy"||s.action=="AflSell")
        return "AFL|" + Escape(s.symbol) + "|" + Escape(s.signalTimeIso);
    return Escape(s.strategy) + "|" + Escape(s.symbol) + "|" +
        Escape(s.action) + "|" + Escape(s.signalTimeIso);
}
inline std::string Encode(const Signal& s) {
    if(s.strategy.empty()||s.strategy.size()>100||s.symbol.empty()||s.symbol.size()>100||
        (s.action!="Buy"&&s.action!="Sell"&&s.action!="AflBuy"&&s.action!="AflSell")||(s.direction!="CE"&&s.direction!="PE")||
        s.signalTimeIso.empty()||s.signalTimeIso.size()>50||
        !std::isfinite(s.underlyingPrice)||s.underlyingPrice<=0||s.underlyingPrice>10000000||
        !std::isfinite(s.score)||s.score<0||s.score>100)
        throw std::invalid_argument("Invalid paper signal");
    std::ostringstream os; os.imbue(std::locale::classic());
    os<<std::setprecision(12)<<R"({"strategy":)"<<Escape(s.strategy)<<R"(,"symbol":)"<<Escape(s.symbol)
      <<R"(,"action":)"<<Escape(s.action)<<R"(,"direction":)"<<Escape(s.direction)
      <<R"(,"barCloseUtc":)"<<Escape(s.signalTimeIso)<<R"(,"timeframeMinutes":15,"underlyingPrice":)"
      <<s.underlyingPrice<<R"(,"score":)"<<s.score<<"}";
    return os.str();
}
}
