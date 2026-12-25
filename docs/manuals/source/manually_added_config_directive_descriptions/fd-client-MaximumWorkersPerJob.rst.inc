.. note::
   These worker threads are mostly used to compute checksums and to compress data.
   If this is set to at least 1, bareos will use a separate thread for sending data.
   When PKI Encryption is enabled, the sending thread also encrypts the data.
