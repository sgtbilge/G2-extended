#include "g2/proto/link.hpp"

#include <utility>

namespace g2::proto {

LocalLink::LocalLink(std::unique_ptr<Transport> transport, Client::Options options)
    : transport_(std::move(transport)), client_(*transport_, clock_, options)
{
}

LocalLink::~LocalLink() = default;

} // namespace g2::proto
