#!/usr/bin/env bash
set -euo pipefail

# Configuration: EU-qualified RFC 3161 endpoint
TSA_URL="http://timestamp.sectigo.com/qualified"

if [ "$#" -lt 2 ]; then
    echo "Usage: $0 <output_name> <file_or_dir_1> [file_or_dir_2 ...]"
    echo "Example: $0 project_backup ./docs ./source_code"
    exit 1
fi

OUTPUT_BASE="$1"
shift

ARCHIVE="${OUTPUT_BASE}.tar.gz"
SIG_FILE="${ARCHIVE}.sig"
TSQ_FILE="${ARCHIVE}.tsq"
TSR_FILE="${ARCHIVE}.tsr"

echo "1. Bundling files into ${ARCHIVE}..."
tar -czf "$ARCHIVE" "$@"

echo "2. Creating detached GPG signature (${SIG_FILE})..."
gpg --detach-sign --output "$SIG_FILE" "$ARCHIVE"

echo "3. Generating SHA-512 timestamp query..."
openssl ts -query -data "$SIG_FILE" -no_nonce -sha512 -cert -out "$TSQ_FILE"

echo "4. Requesting eIDAS-qualified timestamp from ${TSA_URL}..."
HTTP_STATUS=$(curl -s -w "%{http_code}" -H "Content-Type: application/timestamp-query" \
    --data-binary "@${TSQ_FILE}" "$TSA_URL" -o "$TSR_FILE")

# Clean up temporary query file
rm -f "$TSQ_FILE"

if [ "$HTTP_STATUS" -ne 200 ] || [ ! -s "$TSR_FILE" ]; then
    echo "Error: TSA server returned HTTP $HTTP_STATUS or empty response."
    rm -f "$TSR_FILE"
    exit 1
fi

echo "Success! Keep these 3 files together as your proof:"
echo "  - Archive:   $ARCHIVE"
echo "  - Signature: $SIG_FILE"
echo "  - Timestamp: $TSR_FILE"
