# ufedmd - A userspace flash ECC & data management daemon

`ufedmd` is a userspace daemon that uses the `ufedm` kernel module to
manage ECC and data layout of a NAND flash chip.

It uses a chain of codecs - a set of plugin-like encoder and decoders
that can transform the data, according to a known policy, during setup
with a specified configuration for each codec.

Together with `ufedm` and `mtdpartikr`, a `ufedmd` instance be spawned on
an MTD with specific set of erase blocks to handle. 

## Why do you write this program?

The program allows a user to specify their own layout, error correction
engine and specific parameters about the pipeline, to experiment with
management of data and metadata on a flash chip, and discover best paths
and new possible ways of optimizing data capacity & retention.

After `ufedm` proved to work fine (with Hamming SECDED algorithm), I
realized I'd want to learn more about the trade-offs of using algorithms
like BCH and Reed-Solomon and what works best in many use-cases I'd like
to experiment on.

## How can I use this program?

This project is still under development, but it should work
with some basic settings.

You will need to pass a JSON file containing pipelines, codecs and
partitions - each object with its own parameters, for I/O requests.

Check the files in `configs` directory to learn more about actual usage.

Roughly speaking - you need to invoke two commands for starting the
program -

```sh
insmod ufedm.ko # Insert kernel module, then attach it to an MTD

$BUILD_PATH/ufedmd /dev/ufedm_proxyX JSON_CONFIG_FILE # Replace X with number
```

## Bad blocks

`ufedmd` answers bad block requests of the upper MTD, by using the auxiliary
channel of the `ufedm` kernel module. It loads the bad blocks which are marked
on the backing MTD when it starts, and adds blocks that are being marked as bad
on the upper MTD later on.

The table is kept in memory only, so blocks that were marked on the upper MTD
are forgotten when `ufedmd` exits.

Only one program can use the auxiliary channel at a time. If it's already in
use, `ufedmd` prints a warning and handles only page I/O.

## Tests

`run-tests.sh` builds and runs the tests of the configuration parser, the
pipelines and the codecs. They don't need the kernel module, root or any
hardware:

```sh
./run-tests.sh        # all tests
./run-tests.sh span   # only tests with this in their name
```

The tests are built with AddressSanitizer, so memory leaks and invalid memory
accesses are failures too. The same tests run on GitHub for every push.

## License

This project is licensed under the GNU General Public License, version 2 only (GPL-2.0-only), except where otherwise noted.

The files `src/common/hashtable.c` and `src/common/hashtable.h` are derived from/copy code from the original work by Joshua J. Baker and are licensed under the MIT License. See the copyright and license notices in those files for details.

The ufedm project is part of the nfiop project, and is licensed under the
GPL-2.0-only license. 
