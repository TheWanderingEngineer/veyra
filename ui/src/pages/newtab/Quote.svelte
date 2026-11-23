<script lang="ts" module>
  // A short line for the day, chosen from this local list by the date (no network, no tracking). Public-domain
  // authors and traditional proverbs only.
  const QUOTES: readonly (readonly [string, string])[] = [
    ['The journey of a thousand miles begins beneath one’s feet.', 'Lao Tzu'],
    ['It is not that we have a short time to live, but that we waste a lot of it.', 'Seneca'],
    ['Begin at once to live.', 'Seneca'],
    ['Rest is not idleness.', 'John Lubbock'],
    ['Adopt the pace of nature: her secret is patience.', 'Ralph Waldo Emerson'],
    ['Write it on your heart that every day is the best day in the year.', 'Ralph Waldo Emerson'],
    ['Our life is frittered away by detail. Simplify, simplify.', 'Henry David Thoreau'],
    ['Very little is needed to make a happy life.', 'Marcus Aurelius'],
    ['Dwell on the beauty of life. Watch the stars, and see yourself running with them.', 'Marcus Aurelius'],
    ['Well done is better than well said.', 'Benjamin Franklin'],
    ['One today is worth two tomorrows.', 'Benjamin Franklin'],
    ['Lost time is never found again.', 'Benjamin Franklin'],
    ['Energy and persistence conquer all things.', 'Benjamin Franklin'],
    ['Nothing is worth more than this day.', 'Johann Wolfgang von Goethe'],
    ['To see a world in a grain of sand, and a heaven in a wild flower.', 'William Blake'],
    ['Kind words do not cost much. Yet they accomplish much.', 'Blaise Pascal'],
    ['Act well your part; there all the honour lies.', 'Alexander Pope'],
    ['No act of kindness, however small, is ever wasted.', 'Aesop'],
    ['Slow and steady wins the race.', 'Aesop'],
    ['He who has a why to live can bear almost any how.', 'Friedrich Nietzsche'],
    ['The day is short, and the work is much.', 'Rabbi Tarfon'],
    ['Little by little, one travels far.', 'Proverb'],
    ['Fall seven times, stand up eight.', 'Japanese proverb'],
    ['A smooth sea never made a skilled sailor.', 'Proverb'],
    ['The best time to plant a tree was twenty years ago. The second best time is now.', 'Proverb'],
    ['Be not afraid of growing slowly; be afraid only of standing still.', 'Chinese proverb'],
    ['Rome was not built in a day.', 'Proverb'],
    ['Still waters run deep.', 'Proverb'],
  ];

  /** Same line all day, a different one tomorrow. */
  export function quoteFor(date: Date): readonly [string, string] {
    const start = Date.UTC(date.getFullYear(), 0, 0);
    const day = Math.floor((Date.UTC(date.getFullYear(), date.getMonth(), date.getDate()) - start) / 86_400_000);
    return QUOTES[(day + date.getFullYear() * 7) % QUOTES.length]!;
  }
</script>

<script lang="ts">
  const [text, author] = quoteFor(new Date());
</script>

<figure class="quote">
  <blockquote>{text}</blockquote>
  <figcaption>{author}</figcaption>
</figure>

<style>
  /* Last in the page column: pushed to the bottom of the window when there is room, below the content when not. */
  .quote {
    order: 1;
    width: min(560px, 100%);
    margin: auto 0 -56px;
    padding-top: var(--space-4);
    color: var(--ink-2, var(--text-secondary));
    text-align: center;
    text-shadow: var(--ink-shadow, none);
    animation: rise 0.6s var(--ease-standard) both;
  }
  blockquote {
    margin: 0;
    font-family: Georgia, 'Times New Roman', serif;
    font-size: var(--text-lg);
    font-style: italic;
    line-height: 1.45;
  }
  figcaption {
    margin-top: var(--space-1);
    font-size: var(--text-sm);
    opacity: 0.85;
  }
  figcaption::before {
    content: '— ';
  }
  @keyframes rise {
    from {
      opacity: 0;
      transform: translateY(6px);
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .quote {
      animation: none;
    }
  }
</style>
