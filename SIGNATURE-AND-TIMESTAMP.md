PROOF OF ORIGIN BY TIMESTAMP AND CRYPTOGRAPHIC SIGNATURE

The sources and documents of a snapshot of this project were archived,
signed with a public key, and officially timestamped using the Sectigo
Qualified Time Stamping Signer.

The signature timestamp is: Sun 29 Nov 2026 11:52:56 AM EET
Time verified timestamp is: Nov 29 09:53:10 2026 GMT


The timestamp and signature will be part of the eggembt system from version v0.1.0.

The process of producing said signature and timestamp are given
below. The documentation for the procedure is in
./timestamp/how-to-create-a-verfiable-date-in-a-signature.pdf

---

egge@esmeralda:~/src/eggetest/claude4$ ./timestamp/qsign.sh 
Usage: ./timestamp/qsign.sh <output_name> <file_or_dir_1> [file_or_dir_2 ...]
Example: ./timestamp/qsign.sh project_backup ./docs ./source_code
egge@esmeralda:~/src/eggetest/claude4$ ls
build           examples     README.md              TODO.md
cli_test.sh     INSTALL.md   src                    TODO.md~
CMakeLists.txt  journal.md   tests                  TODO-suggestions-by-AI.md
contrib         kimi.md      timestamp              userdoc.md
docs            publication  title-suggestions.txt
egge@esmeralda:~/src/eggetest/claude4$ ./timestamp/qsign.sh ./timestamp/archive *.md ./examples ./src ./tests ./docs
1. Bundling files into ./timestamp/archive.tar.gz...
2. Creating detached GPG signature (./timestamp/archive.tar.gz.sig)...
3. Generating SHA-512 timestamp query...
Using configuration from /usr/lib/ssl/openssl.cnf
4. Requesting eIDAS-qualified timestamp from http://timestamp.sectigo.com/qualified...
Success! Keep these 3 files together as your proof:
  - Archive:   ./timestamp/archive.tar.gz
  - Signature: ./timestamp/archive.tar.gz.sig
  - Timestamp: ./timestamp/archive.tar.gz.tsr
egge@esmeralda:~/src/eggetest/claude4$ openssl ts -reply -in ./timestamp/archive.tar.gz.tsr -text
Using configuration from /usr/lib/ssl/openssl.cnf
Status info:
Status: Granted.
Status description: unspecified
Failure info: unspecified

TST info:
Version: 1
Policy OID: 0.4.0.2023.1.1
Hash Algorithm: sha512
Message data:
    0000 - 28 b3 cb d7 b8 28 b0 41-d2 dd c5 43 1f 78 0c ff   (....(.A...C.x..
    0010 - c5 50 89 fc e8 46 e8 0f-d2 6a 14 ee 5e c6 96 c5   .P...F...j..^...
    0020 - d6 47 fe c9 c8 e7 0a e0-a7 d3 99 a4 95 14 fe d3   .G..............
    0030 - b9 8c a3 ba 12 12 2c 2f-bb d9 ea ea 66 8e 1f f9   ......,/....f...
Serial number: 0xF7948E5853D729AB6F0981398E95AF86826C4875
Time stamp: Nov 29 09:53:10 2026 GMT
Accuracy: 0x01 seconds, unspecified millis, unspecified micros
Ordering: no
Nonce: unspecified
TSA: DirName:/C=ES/O=Sectigo (Europe) SL/CN=Sectigo Qualified Time Stamping Signer #3
Extensions:
qcStatements:
    0.0.......^..
egge@esmeralda:~/src/eggetest/claude4$ gpg --verify ./timestamp/archive.tar.gz.sig
gpg: assuming signed data in './timestamp/archive.tar.gz'
gpg: Signature made Sun 29 Nov 2026 11:52:56 AM EET
gpg:                using EDDSA key 612A157F27BF55CE952B1FA3BE5F887D29BC4C02
gpg: Good signature from "Esa Kettunen (I am also called Egge) <esa.kettunen@gmx.com>" [ultimate]
egge@esmeralda:~/src/eggetest/claude4$ 

The above I performed by myself. My public key is in
./timestamp/egge-public-key.asc and it can also be retrieved
independently from a public keyserver, such as
https://keys.openpgp.org. You would need to import my key to your
keyring first:

gpg --import ./timestamp/egge-public-key.asc

Only then would the above "gpp --verify" work.