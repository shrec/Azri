# exchange

An order-matching exchange in one process: `main <script>` reads the command script `<script>`, a file in the current directory, line by line and prints deterministic text.
Command families: instruments and market phases (instrument, fees, phase), accounts (account, deposit, withdraw, borrow, repay), orders (buy, sell, cancel, amend), time (clock), state (snapshot, restore) and reports (book, trades, portfolio, order, audit).
Prices and quantities are integer ticks. Every rule is stated once, in the header comment of commands.py (Python) and commands.hpp (C++).
