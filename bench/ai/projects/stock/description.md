`stock` reads an inventory journal: a text file with one record per line and words separated by spaces; empty lines and lines starting with `#` are skipped.
`item SKU LOW HIGH` defines an item with reorder point LOW and target level HIGH. A SKU has at most 8 characters from A-Z, 0-9 and `-`; quantities are whole numbers up to 1000000.
`receive SKU QTY` adds stock and lowers the quantity on order (never below 0); `ship SKU QTY` removes stock and fails when more than the quantity on hand is shipped; `return SKU QTY` adds stock; `buy SKU QTY` places a purchase order (quantity on order); `count SKU QTY` sets the quantity on hand after a stocktake; `price SKU CENTS` sets the unit cost.
`order ID SKU QTY` reserves stock for a customer order (ID: up to 6 digits); `fill ID` ships that order and `cancel ID` releases it.
Commands: `levels JOURNAL`, `reorder JOURNAL`, `orders JOURNAL` (open customer orders), `summary JOURNAL`, `value JOURNAL`, `history JOURNAL SKU` and `status JOURNAL SKU`.
`reorder` lists each item whose available quantity (on hand + on order - reserved) is at or below its reorder point, with the quantity that brings it back to its target level.
The first bad record stops the program with `error line N: MESSAGE`. Every error prints one line and exits 1; success exits 0.
