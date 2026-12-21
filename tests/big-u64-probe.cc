/* List(UInt64) copy under Cap'n Proto C++ 1.4.0.
 * Counts are 268435456 and 268435455.
 * The command is recorded in logs/big-u64.txt.
 */
#include <capnp/any.h>
#include <capnp/list.h>
#include <capnp/message.h>
#include <kj/exception.h>

#include <cstdint>
#include <cstdio>

static void one(uint32_t count)
{
	capnp::MallocMessageBuilder src;
	auto list = src.initRoot<capnp::AnyPointer>().initAs<capnp::List<uint64_t>>(
		count);

	list.set(0, 0x5a);
	capnp::MallocMessageBuilder dst;
	auto out = dst.initRoot<capnp::AnyPointer>();

	try {
		out.setAs<capnp::List<uint64_t>>(list.asReader());
		auto got = out.getAs<capnp::List<uint64_t>>();

		std::printf("count %u 1.4.0 returned len %u first %llx\n",
			count, (unsigned)got.size(),
			(unsigned long long)got[0]);
	} catch (const kj::Exception &ex) {
		std::printf("count %u 1.4.0 threw: %s\n", count,
			ex.getDescription().cStr());
	} catch (...) {
		std::printf("count %u 1.4.0 threw unknown\n", count);
	}
}

int main(void)
{
	one(268435456u);
	one(268435455u);
	return 0;
}
