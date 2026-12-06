# AZRI — პროგრამირების ენის მანიფესტი

**სტატუსი:** არქიტექტურული კონცეფცია · v0.1  
**სამუშაო სახელწოდება:** AZRI  
**მიზანი:** ადამიანისა და AI-ისთვის ერთნაირად გამჭვირვალე, უსაფრთხო, სისტემური პროგრამირების ენა, C++-თან შედარებადი Native წარმადობით და ჩაშენებული სკრიპტინგით.

> ენა უნდა ამცირებდეს არასწორი პროგრამის შექმნის შესაძლებლობას, სწორი პროგრამის შექმნის თავისუფლების შეზღუდვის გარეშე. AI-ის გამოყენებამ ადამიანის კონტროლი უნდა გაზარდოს და არა შეამციროს.

## 1. ფუნდამენტური პრინციპები

1. **Human-readable, AI-native:** სრული პროგრამა ადამიანისთვის წაკითხვადი და AI-ისთვის სტრუქტურულად მანიპულირებადი უნდა იყოს.
2. **One language, multiple execution modes:** ერთი და იგივე კოდი უცვლელად ეშვება სკრიპტად, JIT რეჟიმში ან კომპილირდება დამოუკიდებელ executable-ად.
3. **Native performance:** Native რეჟიმის სამიზნეა ეკვივალენტური ოპტიმიზებული C++ კოდის წარმადობა.
4. **Zero-cost abstractions:** სტატიკურად დამტკიცებულ აბსტრაქციებს სავალდებულო Runtime overhead არ უნდა ჰქონდეთ.
5. **No Garbage Collector:** მეხსიერებისა და რესურსების მართვის საფუძველია ენის ჩაშენებული Smart Pointer-ები, Ownership და RAII.
6. **Explicit semantics:** ფარული კონვერტაციები, გვერდითი ეფექტები და არაცხადი ქცევა მაქსიმალურად გამოირიცხება.
7. **Verification by design:** ტიპები, კონტრაქტები, ეფექტები და ინვარიანტები ენის ნაწილია და არა დამატებითი Framework.
8. **Stable interfaces:** ABI და საჯარო API თავიდანვე თავსებადობის პრინციპით ვითარდება.
9. **Human sovereignty:** ადამიანს ყოველთვის აქვს პროგრამის გაგების, შეცვლის, შემოწმებისა და AI-ის უფლებების შეზღუდვის შესაძლებლობა.
10. **Interoperability first:** არსებული ეკოსისტემა გამოიყენება და არ გადაიწერება აუცილებლობის გარეშე.

## 2. ერთიანი Language Core

საწყისი იმპლემენტაცია დაიწერება C++-ზე. კომპილატორი, ინტერპრეტერი და JIT იქნება ერთი ენობრივი ბირთვის კომპონენტები და არა დამოუკიდებელი სემანტიკური სისტემები.

```text
Human-readable source       AI / Semantic API
          │                         │
          └───────────┬─────────────┘
                      ▼
          Canonical Semantic Graph
                      │
          Symbol Resolution / Types
                      │
          Contracts / Effects / Ownership
                      │
                Verified IR
                      │
               IR Optimization
           ┌──────────┼──────────┐
           ▼          ▼          ▼
       Bytecode      JIT        AOT
          VM       Native      Native
           └──────────┼──────────┘
                Shared Runtime / ABI / FFI
```

Language Core მოიცავს Lexer/Parser-ს, სახელების ამომცნობ სისტემას, ტიპების სისტემას, სემანტიკურ გრაფს, კონტრაქტებისა და ეფექტების ვერიფიკატორს, IR გენერატორსა და ოპტიმიზატორს. შესრულების backend-ები ამავე ბირთვის პროდუქტს იყენებენ.

ბირთვი უნდა იყოს ჩაშენებადი ბიბლიოთეკა (`libAZRI`) სტაბილური C ABI-ით. შიდა C++ ABI არ უნდა გახდეს გარე ინტეგრაციის მოთხოვნა. თვითკომპილაცია (self-hosting) შესაძლებელია მომავალში, მაგრამ არ არის აუცილებელი მიზანი.

## 3. ერთი კოდი — ყველა შესრულების რეჟიმი

არ არსებობს ცალკე სკრიპტული დიალექტი, `@script` ან `@native` სავალდებულო ატრიბუტები. შესრულების რეჟიმს მომხმარებელი ან გამშვები გარემო ირჩევს.

```bash
AZRI run calculator.ax             # ინტერპრეტირებული რეჟიმი
AZRI run calculator.ax --jit       # JIT
AZRI check calculator.ax           # შემოწმება გაშვების გარეშე
AZRI build calculator.ax --bytecode
AZRI build calculator.ax --native
AZRI test calculator.ax
```

ყველა რეჟიმი გადის ერთსა და იმავე სემანტიკურ შემოწმებას. სკრიპტი არ არის ნაკლებად ტიპიზებული ან ნაკლებად უსაფრთხო პროგრამა. ერთი და იგივე შემავალი მონაცემებისთვის, გარემოსა და განსაზღვრული შესრულების პირობებში შედეგები, შეცდომები და რესურსების სიცოცხლის ციკლი ეკვივალენტური უნდა იყოს. დროის, კონკურენტული შესრულებისა და გარე სისტემების არადეტერმინისტული ქცევა ამ გარანტიის ცალკე განსაზღვრულ საზღვრებშია.

ინტერპრეტერი ასრულებს შემოწმებულ IR-ს ან მისგან მიღებულ ტიპიზებულ Bytecode-ს. Native backend ქმნის მანქანურ კოდს; ასემბლერის ტექსტური შუალედური ეტაპი სავალდებულო არ არის.

Incremental Compilation ცვლილებებისას მხოლოდ დაზიანებულ სემანტიკურ კვანძებსა და დამოკიდებულებებს გადაამუშავებს. ერთი ფუნქციის ცვლილებამ უმიზეზოდ არ უნდა გამოიწვიოს მთელი პროექტის კომპილაცია.

## 4. სინტაქსი და ტიპების სისტემა

სინტაქსი უნდა იყოს კომპაქტური, კანონიკური და ადამიანისთვის ადვილად გასაგები. ერთი სემანტიკური მოქმედებისთვის ზედმეტი სინტაქსური ალტერნატივები არ შემოდის. მოდულები, კოლექციები, შეცდომების დამუშავება და ასინქრონული ოპერაციები ერთგვაროვან წესებს ემორჩილება.

- სტატიკური ტიპიზაცია და ლოკალური ტიპების ინფერენსი.
- სემანტიკური ტიპები, ერთეულები და შეზღუდული მნიშვნელობების ტიპები (refinement types).
- სახელდებული არგუმენტები, განსაკუთრებით მრავალპარამეტრიან საჯარო ინტერფეისებში.
- `Option<T>` არარსებული მნიშვნელობისთვის; `Result<T, E>` მოსალოდნელი შეცდომისთვის.
- ამომწურავი `match` და შედეგების სავალდებულო დამუშავება.
- Typestate და მდგომარეობებს შორის ფორმალურად აღწერილი გადასვლები.
- არაცხადი კონვერტაციების, თვითნებური operator overloading-ისა და ფარული ქცევის შეზღუდვა.

```rust
type UserId = semantic UInt64
type ProductId = semantic UInt64
type Pixels = semantic UInt32
type PositiveInt = Int64 where value > 0
```

`UserId` და `ProductId` ერთმანეთში არ გადაირევა, მაგრამ Native კოდში ორივე 64-ბიტიან რიცხვად შეიძლება დარჩეს, დამატებითი wrapper-ის გარეშე.

## 5. კონტრაქტები, ეფექტები და ვერიფიკაცია

ფუნქციას ფორმალურად აღეწერება წინაპირობები (`requires`), შედეგის გარანტიები (`ensures`), დასაშვები ეფექტები (`effects`) და შეცდომები. კონტრაქტები უნდა იყოს მანქანურად წაკითხვადი და დამოუკიდებლად შემოწმებადი.

```rust
fn divide(a: Int64, b: Int64) -> Result<Int64, ArithmeticError>
effects: none
{
    guard b != 0 else error DivisionByZero
    return checked(a / b)
}
```

`checked` მოიცავს შესაბამისი არითმეტიკული გადავსების შემოწმებასაც. დაუმტკიცებელი წინაპირობა არ შეიძლება ჩუმად ჩაითვალოს ჭეშმარიტად.

ეფექტების სისტემა უნდა აღწერდეს მეხსიერების ცვლილებას, IO-ს, ქსელს, პროცესებსა და სხვა გარე მოქმედებებს. სტატიკური შემოწმებით დადასტურებული კონტრაქტები მანქანურ კოდში დამატებით შემოწმებას აღარ საჭიროებს; დანარჩენი შემოწმებები Runtime-ზე შესრულდება ან კომპილაცია უარყოფილი იქნება შესაბამისი პოლიტიკის მიხედვით.

ფორმალური ვერიფიკაცია ვერ ჩაანაცვლებს მოთხოვნების სისწორის შემოწმებას: არასწორად აღწერილი კონტრაქტის დაკმაყოფილება არ ნიშნავს სწორი ბიზნესლოგიკის შექმნას.

## 6. მეხსიერება: Smart Pointers და RAII ენის შიგნით

Garbage Collector არ არის საჭირო და არ იქნება ენის სავალდებულო მექანიზმი. Smart Pointer-ები ენის ტიპების სისტემის პირველი კლასის კონსტრუქციებია, არა უბრალოდ სტანდარტული ბიბლიოთეკის wrapper-ები.

| ტიპი | სემანტიკა | Runtime ფასი |
|---|---|---|
| `T` | Value type | დამატებითი ფასი არ მოეთხოვება |
| `Own<T>` | ექსკლუზიური მფლობელობა | Reference counting არ სჭირდება |
| `Shared<T>` | გაზიარებული მფლობელობა | Reference counting |
| `Weak<T>` | სუსტი არამფლობელი მიმართვა | სიცოცხლის ციკლის შემოწმება |
| `Ref<T>` | დროებითი წაკითხვადი მიმართვა | Reference counting არ სჭირდება |
| `Mut<T>` | ექსკლუზიური ცვლადი მიმართვა | Reference counting არ სჭირდება |
| `Raw<T>` | დაბალი დონის მისამართი | ექსპლიციტური unsafe საზღვარი |

ნაგულისხმევი მექანიზმია Value semantics და ექსკლუზიური ownership; Shared ownership მხოლოდ მიზანმიმართულად გამოიყენება. მფლობელობის გადაცემა ექსპლიციტურია. გადაცემული ობიექტის ხელახალი გამოყენება კომპილაციის შეცდომაა.

```rust
let image = Own<Image>.create()
let processor = ImageProcessor.create(image: move image)
```

RAII ვრცელდება მეხსიერებაზე, ფაილებზე, Socket-ებზე, Mutex-ებზე, მონაცემთა ბაზის კავშირებზე, GPU რესურსებსა და სხვა მართვად რესურსებზე. რესურსები განსაზღვრული წესით თავისუფლდება Scope-ის დასრულებისა და მართვადი შეცდომის დროს. პროცესის იძულებითი შეწყვეტა ამ გარანტიის მიღმაა.

```rust
fn file_size(path: Path) -> Result<UInt64, IOError> {
    let file = try File.open(path)
    let data = try file.read_all()
    return Ok(data.size)
}
```

`close`, `delete` და `free` ყოველდღიური უსაფრთხო კოდის აუცილებელი ნაწილი არ უნდა იყოს. რესურსის გათავისუფლების შეცდომებისთვის, სადაც ისინი მნიშვნელოვანია, ცალკე ექსპლიციტური ოპერაცია უნდა არსებობდეს.

კომპილატორი ამოწმებს dangling references-ს, use-after-move-ს, aliasing-სა და lifetime-ებს. Lifetime inference უნდა იყოს მაქსიმალურად ავტომატური, მაგრამ რთული შემთხვევებისთვის მკაფიო ანოტაციები დასაშვებია. Shared ownership-ის ციკლებისთვის გამოიყენება Weak მიმართვები და შესაძლებელი სტატიკური ანალიზი; arbitrary runtime გრაფის ყველა ციკლის სტატიკურად აღმოჩენა გარანტირებული არ არის.

Stack, Heap, Arena, Pool და Custom allocator მხარდაჭერილია. ინტერპრეტერი და Native რეჟიმი იყენებენ ერთსა და იმავე ownership და destruction სემანტიკას. მრავალნაკადიანი გაზიარებისთვის განისაზღვრება უსაფრთხო atomic reference counting და სინქრონიზაციის წესები.

## 7. Native წარმადობა და დაბალი დონე

Native რეჟიმი არ უნდა მოითხოვდეს სავალდებულო მძიმე VM-ს, GC-ს, Reflection metadata-ს ან კომპილატორის ჩაშენებას executable-ში. პროგრამაში ხვდება მხოლოდ საჭირო კომპონენტები.

მხარდაჭერის სამიზნეებია:

- ფიზიკური layout, alignment, AoS/SoA და cache locality;
- SIMD, CPU intrinsics, bitwise ოპერაციები და POPCOUNT;
- Atomic operations და მკაფიო memory ordering;
- Inline assembly, კონტროლირებადი pointer arithmetic და memory-mapped IO;
- სისტემური გამოძახებები, GPU/compute ინტეგრაცია და bare-metal პროფილი;
- Inlining, constant folding, DCE, register allocation, escape analysis, vectorization, generic specialization, LTO, PGO და bounds-check elimination.

```rust
fn popcount(value: UInt64) -> UInt32
effects: none
{
    return intrinsic.cpu.popcount(value)
}
```

აპარატურული მხარდაჭერის შემთხვევაში ფუნქცია შეიძლება პირდაპირ შესაბამის CPU ინსტრუქციად გარდაიქმნას. Unsafe ოპერაციები მკაფიო საზღვრებშია მოქცეული და მათი გამოყენება პროექტის პოლიტიკით კონტროლდება.

C++-ის წარმადობა არის გაზომვადი სამიზნე და არა წინასწარ დადასტურებული ფაქტი. შედარება უნდა ხდებოდეს ერთნაირი ალგორითმით, მონაცემთა განლაგებით, უსაფრთხოების სემანტიკითა და ოპტიმიზაციის პირობებით. ინტერპრეტერს არ მოეთხოვება AOT-ის იდენტური სიჩქარე.

## 8. სემანტიკური გრაფი და AI-ის ინტერფეისი

პროგრამის ლოგიკური მოდელი მოიცავს AST-ს, სტაბილურ SymbolID-ებს, ტიპებს, კონტრაქტებს, გამოძახებებს, დამოკიდებულებებს, ownership კავშირებსა და ცვლილებების გავლენას.

AI-ს უნდა შეეძლოს როგორც სრული ტექსტური კოდის წაკითხვა, ისე მოკლე სემანტიკური ბარათის მიღება. კომპილატორი თავად უზრუნველყოფს ინდექსს; გარე SourceGraph-ის აგება ენისთვის სავალდებულო არ არის.

```text
project.open()
symbol.search()
symbol.get_source()
symbol.get_signature()
symbol.get_contract()
symbol.get_dependencies()
symbol.get_callers()
symbol.get_ownership()
edit.create_function()
edit.replace_expression()
edit.modify_contract()
compiler.validate()
compiler.get_diagnostics()
```

MCP არის ამ API-ის ერთ-ერთი სატრანსპორტო ფენა და არა ენის სემანტიკის იმპლემენტაცია. იგივე API ხელმისაწვდომია C ABI-ით, CLI-ით და თავად AZRI-ის პროგრამებიდან.

```rust
import System.Compiler
let project = Compiler.open("./project")
for function in project.functions() {
    print(function.source)
    print(function.contract)
    print(function.dependencies)
}
```

ენა უნდა იყოს self-describing, self-inspecting, self-documenting და კონტროლირებადად self-modifying. AI-სთვის ხელმისაწვდომია გრამატიკა, ყველა ლეგალური ოპერაცია, კონკრეტული ვერსიის API, მაგალითები და დიაგნოსტიკა. ახალ ენაზე LLM-ის სპეციალური ტრენინგი სავალდებულო წინაპირობა არ უნდა იყოს, თუმცა ეფექტურობა ექსპერიმენტულად მოწმდება.

## 9. ადამიანის კონტროლი და გამჭვირვალობა

ტექსტური და სემანტიკური წარმოდგენები ორმხრივად გარდაქმნადი უნდა იყოს. ადამიანის ხელით ცვლილება აისახება გრაფში; AI-ის სემანტიკური ცვლილება — ტექსტურ კოდში. ტექსტში არ უნდა დაიკარგოს შესრულებადი ლოგიკა, კომენტარები ან დოკუმენტაცია. ფორმატირების შენარჩუნების ზუსტი პოლიტიკა განისაზღვრება ენის სპეციფიკაციით.

არ არსებობს ფარული შესრულებადი ლოგიკა, რომელიც ადამიანს ვერ ეჩვენება. Metaprogramming, Reflection და გენერირებული კოდი ექსპლიციტური და აუდიტირებადია. გენერირებული კოდის სრული წარმოდგენა ხელმისაწვდომი უნდა იყოს.

ცვლილებები ტრანზაქციულია:

```rust
let change = project.begin_change()
change.modify_function(symbol, body)
change.add_test(test)
let report = change.verify()
if report.valid {
    change.commit()
} else {
    change.rollback()
}
```

ყოველ ცვლილებას აქვს ავტორი, სემანტიკური და ტექსტური diff, გავლენის ანალიზი და ვერიფიკაციის ისტორია. პოლიტიკის მიხედვით შესაძლებელია ადამიანის თანხმობის მოთხოვნა ABI-ის, უსაფრთხოების წესების, კონტრაქტებისა და მონაცემთა სქემის ცვლილებაზე.

AI-ს არ შეუძლია საკუთარი უფლებების გაზრდა, აუდიტის წაშლა ან ვერიფიკაციის გვერდის ავლა ნებადართული ინტერფეისით. რეალური აღსრულებისთვის საჭიროა OS sandbox, წვდომის კონტროლი და დაცული აუდიტის საცავი; კომპილატორის წესები მარტო ვერ შეაჩერებს პროცესს, რომელსაც უშუალოდ ფაილების ან სისტემის შეცვლის შეუზღუდავი უფლება აქვს.

## 10. დიაგნოსტიკა და ტესტირება

კომპილატორის დიაგნოსტიკა ხელმისაწვდომია ადამიანისთვის გასაგები ტექსტითა და სტრუქტურირებული ფორმით.

```json
{
  "code": "SEMANTIC_TYPE_MISMATCH",
  "node_id": 18272,
  "expected": "UserId",
  "received": "ProductId",
  "allowed_repairs": ["replace_argument"]
}
```

დიაგნოსტიკა უნდა შეიცავდეს წყაროს მდებარეობას, SymbolID-ს, დაკავშირებულ კვანძებს და შესაძლო გამოსწორების ვარიანტებს. შემოთავაზებული გამოსწორება არ არის მისი სისწორის გარანტია.

Unit tests, property-based tests, integration tests და contract checks პირველი კლასის ინსტრუმენტებია. სადაც თვისების ფორმალურად დამტკიცება შეუძლებელია, გენერირებულ მაგალითებზე ტესტირება შეიძლება გამოყენებულ იქნეს, მაგრამ არ ჩაითვლება ფორმალურ მტკიცებულებად.

Interpreter/JIT/AOT backend-ები ერთიანი conformance suite-ით მოწმდება. Differential testing შეადარებს შედეგებს, შეცდომებსა და დაკვირვებად ეფექტებს. Compiler fuzzing, sanitizers და regression tests აუცილებელია.

## 11. ABI, FFI და ჩაშენებადობა

სტაბილური C ABI უნდა მოიცავდეს version negotiation-ს, ფუნქციების რეგისტრაციას, opaque handles-ს, რესურსების მფლობელობის წესებს, შეცდომების გადაცემასა და მონაცემთა ფიზიკური განლაგების კონტრაქტებს. ABI-ის ცვლილება არ უნდა მოხდეს ჩუმად; შეუთავსებელი გაფართოება საჭიროებს ახალ ვერსიას ან ადაპტერს.

C ბიბლიოთეკებთან პირდაპირი FFI და C++ ბიბლიოთეკებთან C-compatible wrapper-ები აუცილებელია. C header-ებიდან binding-ის ავტომატური გენერაცია სასურველი სტანდარტული ფუნქციაა.

```bash
AZRI bind sqlite3.h --library sqlite3
```

Header ყოველთვის არ აღწერს ownership-ს, nullability-ს, thread safety-ს ან გვერდით ეფექტებს. ამიტომ ავტომატური binding-ის შემდეგ საჭიროა დამატებითი კონტრაქტები და შემოწმებადი wrapper-ები. გარე Native კოდი ნდობის საზღვარია.

```cpp
AZRIEngine engine;
engine.Register("get_data", GetData);
engine.Load("automation.ax");
engine.Call("main");
engine.Compile("automation.ax", "automation");
```

ეს კონცეპტუალური C++ embedding API-ია. ჩაშენებულ რეჟიმში Host განსაზღვრავს ხელმისაწვდომ ფუნქციებს, რესურსების ლიმიტებსა და უფლებებს. არანდობილი სკრიპტის sandbox-ში Native FFI და unsafe ოპერაციები ნაგულისხმევად მიუწვდომელია.

## 12. ეკოსისტემა და სტანდარტული ბიბლიოთეკა

ეკოსისტემის შექმნა კომპილატორის პარალელურად მიმდინარეობს. არსებული გამოცდილი ბიბლიოთეკების გამოყენება პრიორიტეტულია: SQLite, libpq, libcurl, libuv, OpenSSL, libsodium, SDL, Cairo, Skia, FFmpeg, zlib, Zstandard, GMP და სხვა.

სტაბილური სტანდარტული ინტერფეისების სამიზნეებია:

```text
System.Collections   System.Memory       System.IO
System.Time          System.Math         System.Process
System.Threading     System.Network      System.HTTP
System.WebSocket     System.Crypto       System.Database
System.JSON          System.XML          System.Serialization
System.Compression   System.Graphics     System.UI
System.Audio         System.Testing      System.Compiler
System.Reflection
```

ეს არ ნიშნავს ყველა ბიბლიოთეკის ყველა executable-ში ჩაშენებას. ბირთვი მსუბუქია, კომპონენტები მოდულურია და დამოკიდებულებები ექსპლიციტურია.

Package Manager ერთიანი CLI-ის ნაწილია:

```bash
AZRI new myapp
AZRI add http
AZRI build
AZRI test
AZRI publish
```

პაკეტებს აქვთ versioned API/ABI, დამოკიდებულებების lockfile, მანქანურად წაკითხვადი exports, კონტრაქტები, საჭირო capabilities და ვერიფიკაციის სტატუსი. საჭიროა reproducible builds, integrity checks და სანდო provenance. AI არ უნდა დაეყრდნოს მოძველებულ ან გამოგონილ API-ს.

## 13. საჩვენებელი პროგრამა

ქვემოთ მოცემული სინტაქსი კონცეპტუალურია და არა უკვე არსებული კომპილატორის მიერ მხარდაჭერილი გრამატიკა.

```rust
module Calculator

import System.IO

enum Operation { Add, Subtract, Multiply, Divide }
enum CalcError { DivisionByZero, Overflow }

fn calculate(left: Int64, right: Int64, op: Operation)
    -> Result<Int64, CalcError>
effects: none
{
    match op {
        Add      => checked(left + right)
        Subtract => checked(left - right)
        Multiply => checked(left * right)
        Divide   => {
            guard right != 0 else error DivisionByZero
            checked(left / right)
        }
    }
}

test calculate {
    case "addition":
        expect calculate(left: 10, right: 5, op: Add) == Ok(15)
    case "zero division":
        expect calculate(left: 10, right: 0, op: Divide)
            == Error(DivisionByZero)
}

entry main() -> ExitCode
effects: io.stdout
{
    let result = calculate(left: 25, right: 5, op: Divide)
    match result {
        Ok(value) => { print(value); return ExitCode.Success }
        Error(err) => { print(err); return ExitCode.Failure }
    }
}
```

პროგრამა ერთნაირად უნდა მუშაობდეს `AZRI run calculator.ax` და `AZRI build calculator.ax --native` რეჟიმებში. UI პროგრამებისთვის დამატებით შეიძლება არსებობდეს ტიპიზებული დეკლარაციული view/state/action სისტემა სტანდარტულ UI მოდულში.

## 14. განვითარების სტრატეგია

პირველი ეტაპი — ენის ფორმალური სპეციფიკაცია, ტიპები, ownership/RAII, კონტრაქტების საბაზისო მოდელი, კანონიკური წყარო და სემანტიკური API.

მეორე ეტაპი — C++ Language Core, ტიპიზებული IR, Bytecode VM, ჩაშენებადი C ABI, CLI, დიაგნოსტიკა და conformance tests.

მესამე ეტაპი — Native backend (თავდაპირველად არსებული backend-ის ან საკუთარი emitter-ის არჩევით), FFI, ოპტიმიზაციები, incremental compilation და JIT. სამიზნე არქიტექტურებია x86-64, ARM64 და შემდგომ RISC-V.

მეოთხე ეტაპი — სტანდარტული მოდულები, ავტომატური binding-ები, Package Manager, IDE და MCP ინტეგრაცია; ეკოსისტემის განვითარება პარალელურად შეიძლება დაიწყოს უფრო ადრეც.

მეხუთე ეტაპი — რეალური პროექტებით ვალიდაცია. AIWorkHub-ის Recipe-ები და ავტომატიზაცია, BitNN-ის ბიტური ოპერაციები და UltrafastSecp256k1-ის გამოთვლითი ბირთვები შესაძლო საცდელი მიმართულებებია.

## 15. წარმატების გაზომვადი კრიტერიუმები

| მიმართულება | გასაზომი მაჩვენებელი |
|---|---|
| AI ეფექტურობა | first-pass compile rate, ფუნქციური ტესტების წარმატება, ტოკენები, repair iterations |
| ადამიანის კონტროლი | სრული source round-trip, audit coverage, ცვლილებების წაკითხვადობა |
| Native წარმადობა | C++-თან throughput, latency, memory footprint, binary size |
| სკრიპტინგი | startup latency, VM throughput, embedding overhead |
| სემანტიკური თანხვედრა | Interpreter/JIT/AOT differential tests |
| უსაფრთხოება | ownership violations, FFI boundary tests, sandbox escape tests |
| განვითარების სიჩქარე | incremental check/build latency, დიაგნოსტიკის სიზუსტე |
| ეკოსისტემა | რეალურად გამოსაყენებელი მოდულები, FFI თავსებადობა, reproducible builds |

AI ბენჩმარკები უნდა შედარდეს ერთსა და იმავე ამოცანებზე, მოდელებზე და ბიუჯეტზე, C++, Rust, Go და Python-ის შესაბამისი ინსტრუმენტებით. ენის ეფექტი უნდა განვასხვაოთ სემანტიკური ინსტრუმენტების ეფექტისგან.

## 16. ჯერ გადასაწყვეტი არქიტექტურული საკითხები

- ფორმალური memory model, aliasing და concurrency წესები.
- Lifetime inference-ის ზუსტი ალგორითმი და Shared ownership-ის პოლიტიკა.
- Overflow, floating-point, panic და destruction სემანტიკა.
- კანონიკური source/graph შენახვის ფორმატი, სტაბილური ID-ები და Git merge.
- IR/Bytecode სპეციფიკაცია და Native/JIT backend-ის არჩევანი.
- კონტრაქტების დამტკიცების მექანიზმი და Runtime შემოწმებების პოლიტიკა.
- სტაბილური ABI-ის ვერსიონირება და მონაცემთა layout-ის თავსებადობა.
- Sandbox-ის უსაფრთხოების მოდელი და FFI ნდობის საზღვრები.
- ზუსტი გრამატიკა, სტანდარტული ბიბლიოთეკის საზღვრები და პაკეტების მართვა.

ეს მანიფესტი ადგენს მიზნებსა და შეზღუდვებს. იგი არ აცხადებს, რომ ენა უკვე იმპლემენტირებულია ან ყველა მიზანი დამტკიცებულია. მაგალითები დიზაინის ილუსტრაციაა; ტექნიკური სპეციფიკაცია და ბენჩმარკები უნდა განსაზღვრავდეს რეალურ გარანტიებს.

---

**AZRI-ის მიზანი არ არის მხოლოდ კიდევ ერთი პროგრამირების ენის შექმნა. მიზანია ერთიანი პროგრამირებადი გარემო, რომელშიც ადამიანი და AI ერთსა და იმავე გასაგებ, ფორმალურად შემოწმებად პროგრამაზე მუშაობენ; ხოლო შედეგი სურვილისამებრ არის სკრიპტი, ჩაშენებული მოდული ან მაღალი წარმადობის დამოუკიდებელი Native executable.**
